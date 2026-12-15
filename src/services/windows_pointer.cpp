#include "x64arm/windows_services.hpp"
#include "x64arm/windows_pointer.hpp"
#include "x64arm/windows_geometry.hpp"
#include "x64arm/unicode.hpp"
#include "gui_cursor_bounds.hpp"
#include "ansi_codepage.hpp"
#include <algorithm>
#include <bit>
#include <cmath>

namespace x64arm {
namespace {
using Rect=std::array<std::int32_t,4>;
Rect pointer_screen(const std::vector<GuiMonitor>& monitors,std::uint64_t monitor){
    if(!monitor)return gui_virtual_screen_bounds(monitors);
    return monitors[monitor<=monitors.size()?monitor-1:0].rect;
}
Rect physical_bounds(const input::PointerDevice& device,const Rect& screen){
    if(device.himetric_rectangle)return *device.himetric_rectangle;
    // 未提供實際尺寸時沿用客體 96 DPI，把像素長度換成百分之一毫米。
    const auto extent=[&](unsigned axis){
        const auto pixels=std::int64_t{screen[axis+2]}-screen[axis];
        return static_cast<std::int32_t>(std::min<std::int64_t>(INT32_MAX,pixels*2540/96));
    };
    return {0,0,extent(0),extent(1)};
}
std::int32_t extent(const Rect& rect,unsigned axis){
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(
        std::int64_t{rect[axis+2]}-rect[axis],0,INT32_MAX));
}
void put(std::span<std::uint8_t> bytes,unsigned offset,std::uint64_t value,unsigned size=4){
    for(unsigned i=0;i<size;++i)bytes[offset+i]=static_cast<std::uint8_t>(value>>(i*8));
}
std::uint32_t type(const input::PointerDevice& d){return d.type<=2?3U:d.type==3?2U:5U;}
std::int32_t mapped(std::int32_t value,std::int32_t lo,std::int32_t hi,std::int32_t dest_lo,std::int32_t dest_hi){
    if(hi<=lo)return dest_lo;
    const auto span=static_cast<std::int64_t>(hi)-lo,range=static_cast<std::int64_t>(dest_hi)-dest_lo;
    const auto relative=static_cast<std::int64_t>(std::clamp(value,lo,hi))-lo;
    return static_cast<std::int32_t>(dest_lo+static_cast<std::int64_t>(static_cast<std::uint64_t>(relative)*static_cast<std::uint64_t>(range)/static_cast<std::uint64_t>(span)));
}
std::vector<std::uint8_t> device_bytes(const PointerDeviceState& d,std::uint64_t handle,bool small){
    std::vector<std::uint8_t> bytes(small?1064:1080);const unsigned unit=small?4:8;
    put(bytes,0,1);put(bytes,small?4:8,handle,unit);put(bytes,small?8:16,d.device.type);
    put(bytes,small?12:24,d.monitor,unit);put(bytes,small?16:32,d.first_cursor());put(bytes,small?20:36,d.device.max_contacts,2);
    auto text=utf8_to_utf16_lossy(d.device.name);if(text.size()>519){text.resize(519);if(text.back()>=0xd800 && text.back()<=0xdbff)text.pop_back();}
    for(unsigned i=0;i<text.size();++i)put(bytes,(small?22:38)+i*2,text[i],2);return bytes;
}
template<class Fill>
std::uint32_t write_counted_array(GuestMemory& memory,std::uint64_t count_address,std::uint64_t output,
                                  std::uint32_t count,std::size_t stride,Fill fill){
    if(!count_address)return 87;
    const GuestAddress count_slot{count_address};
    memory.check(count_slot,4,Access::Write);
    if(output){
        if(memory.load(count_slot,32)<count){
            memory.store(count_slot,32,count);
            return 122;
        }
        if(count){
            const std::size_t size=count*stride;
            memory.check(GuestAddress{output},size,Access::Write);
            std::vector<std::uint8_t> bytes(size);
            fill(std::span<std::uint8_t>{bytes});
            memory.write(GuestAddress{output},bytes);
        }
    }
    memory.store(count_slot,32,count);
    return 0;
}
std::vector<std::uint8_t> info_bytes(const PointerPacket& packet,std::uint32_t pointer_type,bool small){
    std::vector<std::uint8_t> bytes(small?88:96);const unsigned unit=small?4:8,points=small?24:32;
    put(bytes,0,pointer_type);put(bytes,4,packet.id);put(bytes,8,packet.frame);put(bytes,12,packet.flags);
    put(bytes,16,packet.device,unit);put(bytes,16+unit,packet.window,unit);
    for(unsigned i=0;i<2;++i){put(bytes,points+i*4,std::bit_cast<std::uint32_t>(packet.pixel[i]));put(bytes,points+8+i*4,std::bit_cast<std::uint32_t>(packet.himetric[i]));
        put(bytes,points+16+i*4,std::bit_cast<std::uint32_t>(packet.pixel[i]));put(bytes,points+24+i*4,std::bit_cast<std::uint32_t>(packet.himetric[i]));}
    put(bytes,points+32,packet.time);put(bytes,points+36,1);put(bytes,points+44,packet.keys);put(bytes,points+48,packet.performance,8);put(bytes,points+56,packet.button_change);
    return bytes;
}
std::size_t pointer_record_size(std::uint32_t kind,bool x86){
    const auto base=x86?88U:96U;
    switch(kind){
    case 1:return base;
    case 2:case 5:return base+48;
    case 3:return base+24;
    default:return 0;
    }
}
std::vector<std::uint8_t> pointer_record(const PointerPacket& packet,const PointerDeviceState& device,
                                         std::uint32_t kind,bool x86){
    auto bytes=info_bytes(packet,type(device.device),x86);
    const auto offset=static_cast<unsigned>(bytes.size());
    bytes.resize(pointer_record_size(kind,x86));
    const auto& sample=packet.sample;
    if(kind!=type(device.device))return bytes;
    if(kind==3){
        put(bytes,offset,(sample.barrel?1U:0U)|(sample.inverted?2U:0U)|(sample.eraser?4U:0U));
        put(bytes,offset+4,sample.mask&15U);
        put(bytes,offset+8,sample.pressure);put(bytes,offset+12,sample.rotation);
        put(bytes,offset+16,std::bit_cast<std::uint32_t>(sample.tilt_x));put(bytes,offset+20,std::bit_cast<std::uint32_t>(sample.tilt_y));
    }else if(kind==2 || kind==5){
        put(bytes,offset+4,sample.mask&7U);
        for(unsigned i=0;i<4;++i){
            const auto contact=packet.contact_pixels[i];
            put(bytes,offset+8+i*4,std::bit_cast<std::uint32_t>(contact));
            put(bytes,offset+24+i*4,std::bit_cast<std::uint32_t>(contact));
        }
        put(bytes,offset+40,sample.rotation);put(bytes,offset+44,sample.pressure);
    }
    return bytes;
}
// POINTER_DEVICE_PROPERTY {logicalMin, logicalMax, physicalMin, physicalMax, unit, unitExponent, usagePageId, usageId}（28 bytes）。
struct DeviceProperty {std::int32_t logical_min,logical_max,physical_min,physical_max;std::uint32_t unit,exponent;std::uint16_t page,usage;};
std::vector<DeviceProperty> device_properties(const PointerDeviceState& d,const Rect& screen){
    const auto& rect=d.device.logical_rectangle;const auto physical=physical_bounds(d.device,screen);
    // X／Y 為 HID Generic Desktop；物理範圍是 HIMETRIC（0.01 mm），以 SI 公分（0x11）、指數 −3（半位元組 0xD）表示。
    std::vector<DeviceProperty> list{{rect[0],rect[2],physical[0],physical[2],0x11,0xd,1,0x30},{rect[1],rect[3],physical[1],physical[3],0x11,0xd,1,0x31},
        {0,1024,0,1024,0,0,0xd,0x30}}; // Tip Pressure：與 POINTER_*_INFO 相同的 0～1024 正規化值。
    if(d.device.type<=2){ // 筆：X／Y 傾角 −90～90 度、Twist 0～359 度（英制旋轉 0x14）。
        list.push_back({-90,90,-90,90,0x14,0,0xd,0x3d});list.push_back({-90,90,-90,90,0x14,0,0xd,0x3e});list.push_back({0,359,0,359,0x14,0,0xd,0x41});
    }else if(d.device.type==3){ // 觸控：接觸寬／高（與 X／Y 同單位）與方位角。
        list.push_back({0,extent(rect,0),0,extent(physical,0),0x11,0xd,0xd,0x48});list.push_back({0,extent(rect,1),0,extent(physical,1),0x11,0xd,0xd,0x49});
        list.push_back({0,359,0,359,0x14,0,0xd,0x3f});
    }
    return list;
}
std::int32_t raw_property(const PointerPacket& packet,std::uint16_t page,std::uint16_t usage){
    const auto& s=packet.sample;
    if(page==1)return usage==0x30?s.x:s.y;
    switch(usage){
    case 0x30:return static_cast<std::int32_t>(s.pressure);case 0x3d:return s.tilt_x;case 0x3e:return s.tilt_y;
    case 0x48:return extent(s.contact_rectangle,0);case 0x49:return extent(s.contact_rectangle,1);
    default:return static_cast<std::int32_t>(s.rotation); // Twist／Azimuth
    }
}
}
std::optional<std::uint32_t> PointerInputState::allocate_ids(std::uint32_t count,std::uint64_t replacing){
    constexpr std::uint32_t first=2,end=2562;
    if(!count || count>256 || (devices.size()>=256 && !replacing))return {};
    // 先用未分配過的區段；到達上限時回收已銷毀裝置的連續區段。
    auto start=next_id;
    for(unsigned pass=0;pass<2;++pass){
        while(start<=end-count){
            std::uint32_t next=start;
            for(const auto& [handle,entry]:devices){
                if(handle==replacing)continue;
                const auto limit=entry.starting_id+entry.device.max_contacts;
                if(start<limit && entry.starting_id<start+count)next=std::max(next,limit);
            }
            if(next==start){next_id=start+count;return start;}
            start=next;
        }
        start=first;
    }
    return {};
}
std::span<const WindowsServiceDescriptor> pointer_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        {"user32.dll","RegisterPointerDeviceNotifications",2,0,0,2},
        {"user32.dll","GetPointerDevices",2},{"user32.dll","GetPointerDevice",2},
        {"user32.dll","GetPointerDeviceRects",3},{"user32.dll","GetPointerType",2,0,0,1},
        {"user32.dll","GetPointerDeviceCursors",3},{"user32.dll","GetPointerCursorId",2,0,0,1},
        {"user32.dll","SkipPointerFrameMessages",1,0,0,1},
        {"win32u.dll","NtUserGetPointerInfoList",8,0,0,3},
        {"user32.dll","GetPointerInfo",2,0,0,1},{"user32.dll","GetPointerPenInfo",2,0,0,1},
        {"user32.dll","GetPointerTouchInfo",2,0,0,1},
        // 單一訊息保留投遞時的輸入框架，未合併的訊息各有一筆歷史。
        {"user32.dll","GetPointerFrameInfo",3,0,0,1},{"user32.dll","GetPointerFramePenInfo",3,0,0,1},{"user32.dll","GetPointerFrameTouchInfo",3,0,0,1},
        {"user32.dll","GetPointerInfoHistory",3,0,0,1},{"user32.dll","GetPointerPenInfoHistory",3,0,0,1},{"user32.dll","GetPointerTouchInfoHistory",3,0,0,1},
        {"user32.dll","GetPointerFrameInfoHistory",4,0,0,1},{"user32.dll","GetPointerFramePenInfoHistory",4,0,0,1},{"user32.dll","GetPointerFrameTouchInfoHistory",4,0,0,1},
        {"user32.dll","GetPointerDeviceProperties",3},{"user32.dll","GetRawPointerDeviceData",5,0,0,7},
        // INPUT_MESSAGE_SOURCE：最近取出訊息的裝置與來源；SendMessage 期間改由 GetCIMSSM 取寄送端的來源。
        {"user32.dll","GetCurrentInputMessageSource",1},{"user32.dll","GetCIMSSM",1},
        // 滑鼠是否以 WM_POINTER 傳遞（Windows 8 起）。
        {"user32.dll","EnableMouseInPointer",1},{"user32.dll","EnableMouseInPointerForThread",0},{"user32.dll","IsMouseInPointerEnabled",0},
#define WINTAB_EXPORT(name,ordinal,args,dwords) {"wintab32.dll",#name,args,0,0,dwords},
#include "wintab_exports.inc"
#undef WINTAB_EXPORT
    };return table;
}
#include "windows_wintab.inc"
void WindowsServices::notify_pointer_devices(std::uint32_t message,std::uint64_t device,std::uint32_t change){
    for(const auto& [window,ranges]:pointer_input_->registrations){
        const auto found=gui_.windows.find(window);
        if(found==gui_.windows.end() || found->second.desktop_object!=gui_.input_desktop ||
           (message!=0x238 && !ranges) || gui_.queue.size()>=10000)continue;
        GuiMessage event{window,change,device,message};
        event.thread=found->second.thread;
        event.queue_priority=1;
        enqueue_gui_message(std::move(event));
    }
}
void WindowsServices::poll_pointer_input(){
    if(!pointer_input_ || !input_backend())return;auto& state=*pointer_input_;const auto backend=input_backend();
    const auto devices=backend->pointer_devices();
    for(auto& [handle,entry]:state.devices)if(entry.attached && !entry.injected && std::none_of(devices.begin(),devices.end(),[&](const auto& d){return d.device==entry.device.device;})){
        entry.attached=false;if(entry.in_range)notify_pointer_devices(0x23a,handle,0);entry.in_range=false;notify_pointer_devices(0x238,handle,2);
        std::erase_if(state.current,[&](const auto& item){return item.second.device==handle;});
    }
    for(const auto& device:devices){
        if(device.himetric_rectangle && ((*device.himetric_rectangle)[0]>=(*device.himetric_rectangle)[2] || (*device.himetric_rectangle)[1]>=(*device.himetric_rectangle)[3]))continue;
        if(device.type<1 || device.type>4 || !device.max_contacts || device.max_contacts>256 || device.logical_rectangle[0]>=device.logical_rectangle[2] || device.logical_rectangle[1]>=device.logical_rectangle[3])continue;
        auto identity=state.identities.find(device.device);
        if(identity==state.identities.end()){
            const auto start=state.allocate_ids(device.max_contacts);
            if(!start)continue;
            const auto handle=runtime_.allocate_wait_handle();state.identities.emplace(device.device,handle);
            state.devices.emplace(handle,PointerDeviceState{device,true,false,*start});notify_pointer_devices(0x238,handle,1);
        }else {
            auto& entry=state.devices.at(identity->second);
            if(device.max_contacts>entry.device.max_contacts){
                const auto start=state.allocate_ids(device.max_contacts,identity->second);
                if(!start)continue;
                std::erase_if(state.current,[&](const auto& item){return item.second.device==identity->second;});
                entry.starting_id=*start;
            }
            const bool arrival=!entry.attached;entry.attached=true;entry.device=device;
            if(arrival)notify_pointer_devices(0x238,identity->second,1);
        }
    }
    for(const auto& sample:backend->pointer_samples())deliver_pointer_frame({&sample,1},runtime_.clock_ticks);
}
void WindowsServices::deliver_pointer_frame(std::span<const input::PointerSample> samples,std::uint64_t ticks){
    if(samples.empty())return;
    auto& state=*pointer_input_;
    const auto source=state.identities.find(samples.front().device);
    if(source==state.identities.end())return;
    const auto handle=source->second;
    auto& entry=state.devices.at(handle);
    if(!entry.attached)return;

    const auto frame_id=++state.frame;
    auto frame=std::make_shared<std::vector<PointerPacket>>();
    std::vector<std::pair<std::size_t,std::uint32_t>> messages;
    const auto& rect=entry.device.logical_rectangle;
    const auto display=pointer_screen(gui_monitors(),entry.monitor);
    const auto physical=physical_bounds(entry.device,display);
    for(const auto& sample:samples){
        if(sample.device!=source->first || sample.contact>=entry.device.max_contacts)continue;
        const auto id=entry.starting_id+sample.contact;
        const auto old=state.current.find(id);
        const bool had_contact=old!=state.current.end() && old->second.sample.in_contact;
        const bool had_range=old!=state.current.end() && old->second.sample.in_range;
        PointerPacket packet;
        packet.sample=sample;packet.device=handle;packet.id=id;packet.frame=frame_id;
        for(unsigned i=0;i<2;++i){
            const auto coordinate=i?sample.y:sample.x;
            packet.pixel[i]=mapped(coordinate,rect[i],rect[i+2],display[i],display[i+2]-1);
            packet.himetric[i]=mapped(coordinate,rect[i],rect[i+2],physical[i],physical[i+2]);
        }
        if(sample.mask&1U && (entry.device.type==3 || entry.device.type==4)){
            for(unsigned i=0;i<4;++i){
                const auto axis=i&1U;
                packet.contact_pixels[i]=mapped(sample.contact_rectangle[i],rect[axis],rect[axis+2],display[axis],display[axis+2]-1);
            }
        }
        // 接觸期間保留按下時的目標視窗。
        packet.window=had_contact ? old->second.window : gui_.capture;
        if(!had_contact && !packet.window)packet.window=gui_window_from_point(gui_,packet.pixel[0],packet.pixel[1],gui_.input_desktop);
        const auto target=gui_.windows.find(packet.window);
        if(target!=gui_.windows.end())packet.thread=target->second.thread;
        packet.time=static_cast<std::uint32_t>(ticks/10000);
        packet.performance=ticks;
        packet.keys=(gui_.input_keyboard[16]&0x80U?4U:0U)|(gui_.input_keyboard[17]&0x80U?8U:0U);
        packet.flags=(sample.in_range?2U:0U)|(sample.in_contact?4U|0x10U:0U)|(sample.barrel?0x20U:0U)|0x4000U;
        if(sample.canceled)packet.flags|=0x8000U;
        const bool primary=old!=state.current.end() ? (old->second.flags&0x2000U)!=0 :
            std::none_of(state.current.begin(),state.current.end(),[](const auto& item){return item.second.sample.in_range;});
        if(primary)packet.flags|=0x2000U;
        const bool down=sample.in_contact&&!had_contact, up=!sample.in_contact&&had_contact;
        packet.flags|=down?0x10000U:up?0x40000U:0x20000U;
        packet.button_change=down?1U:up?2U:0U;
        if(!had_range && sample.in_range)packet.flags|=1U;
        if(entry.device.type<=2 && !entry.injected && !state.tablet_contexts.empty())deliver_wintab(packet,entry,had_range);
        if(sample.in_range || sample.in_contact)state.current[id]=packet;
        else state.current.erase(id);

        const auto index=frame->size();
        frame->push_back(packet);
        if(target==gui_.windows.end() || target->second.desktop_object!=gui_.input_desktop)continue;
        if(!had_range && sample.in_range)messages.emplace_back(index,0x249);
        if(sample.in_range || had_contact)messages.emplace_back(index,down?0x246:up?0x247:0x245);
        if(had_range && !sample.in_range)messages.emplace_back(index,0x24a);
    }
    bool range=false;
    for(const auto& [id,active]:state.current){
        if(active.device!=handle || !active.sample.in_range)continue;
        range=true;
        if(active.frame==frame_id || messages.empty())continue;
        auto stationary=active;
        stationary.frame=frame_id;
        stationary.time=static_cast<std::uint32_t>(ticks/10000);
        stationary.performance=ticks;
        stationary.flags=(stationary.flags&~0x70001U)|0x20000U;
        stationary.button_change=0;
        frame->push_back(std::move(stationary));
    }
    if(range!=entry.in_range){
        entry.in_range=range;
        notify_pointer_devices(range?0x239:0x23a,handle,0);
    }
    for(const auto& [index,message]:messages){
        if(gui_.queue.size()>=10000 || state.packets.size()>=10000)break;
        const auto& packet=(*frame)[index];
        const auto token=state.next_packet++;
        state.packets.emplace(token,PointerInputState::MessagePacket{frame,index});
        GuiMessage event{packet.window,packet.id|(std::uint64_t{packet.flags&0xffffU}<<16),
            static_cast<std::uint16_t>(packet.pixel[0])|(std::uint64_t{static_cast<std::uint16_t>(packet.pixel[1])}<<16),message};
        event.thread=packet.thread;event.queue_priority=1;event.injected=true;event.queued_time=packet.time;event.pointer_packet=token;
        const auto kind=entry.device.type;
        event.source_device=static_cast<std::uint8_t>(kind==3?4U:kind==4?0x10U:8U);
        event.source_origin=static_cast<std::uint8_t>(entry.injected?2U:1U);
        enqueue_gui_message(std::move(event));
    }
}
void WindowsServices::remember_pointer_message(const GuiMessage& message){
    if(!pointer_input_)return;auto& state=*pointer_input_;const auto old=state.delivered.find(threads_.current);
    if(old!=state.delivered.end() && old->second!=message.pointer_packet){
        const auto token=old->second;
        if(std::none_of(gui_.queue.begin(),gui_.queue.end(),[&](const auto& item){return item.pointer_packet==token;}))state.packets.erase(token);
        state.delivered.erase(old);
    }
    if(message.pointer_packet && state.packets.contains(message.pointer_packet))state.delivered[threads_.current]=message.pointer_packet;
}
void WindowsServices::release_pointer_input(std::uint64_t window,std::uint64_t thread){
    if(!pointer_input_ || (!window && !thread))return;auto& state=*pointer_input_;
    if(window)state.registrations.erase(window);
    std::erase_if(state.registrations,[&](const auto& item){const auto found=gui_.windows.find(item.first);return found==gui_.windows.end() || (thread && found->second.thread==thread);});
    std::erase_if(state.packets,[&](const auto& item){const auto& packet=item.second.pointer();return (window && packet.window==window) || (thread && packet.thread==thread);});
    std::erase_if(state.current,[&](const auto& item){return (window && item.second.window==window) || (thread && item.second.thread==thread);});
    std::erase_if(state.delivered,[&](const auto& item){return (thread && item.first==thread) || !state.packets.contains(item.second);});
    std::erase_if(state.tablet_contexts,[&](const auto& item){return (window && item.second.window==window) || (thread && item.second.thread==thread);});
    std::erase_if(state.tablet_order,[&](auto handle){return !state.tablet_contexts.contains(handle);});
    std::erase_if(gui_.queue,[&](const auto& message){return message.pointer_packet && !state.packets.contains(message.pointer_packet);});
}
std::optional<std::uint32_t> WindowsServices::invoke_pointer_input(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(service.family=="wintab32.dll")return invoke_wintab(state,memory,service);
    const WindowsCall arg(state,memory,service);const auto name=service.symbol;std::uint64_t result=0;
    const auto fail=[&](std::uint32_t error){last_error_=error;result=0;};
    try {
        if(!pointer_input_)pointer_input_=std::make_shared<PointerInputState>();auto& bridge=*pointer_input_;
        if(name=="IsMouseInPointerEnabled")result=bridge.mouse_in_pointer?1:0;
        else if(name=="EnableMouseInPointer"){
            // 一個程序只能設定一次：第一次呼叫改成指定的狀態；之後狀態不再改變，與目前狀態不同就失敗（ERROR_ACCESS_DENIED）。
            // 滑鼠改以 WM_POINTER 傳遞（PT_MOUSE 封包與 DefWindowProc 轉回舊滑鼠訊息）尚未接上輸入路徑：啟用回 ERROR_NOT_SUPPORTED、
            // 狀態維持關閉，應用程式照常收到 WM_MOUSE* 訊息，IsMouseInPointerEnabled 也如實回報關閉。
            const bool enable=arg(0)!=0;
            if(bridge.mouse_in_pointer_set){if(enable!=bridge.mouse_in_pointer)fail(5);else result=1;}
            else if(enable)fail(50);
            else{bridge.mouse_in_pointer_set=true;bridge.mouse_in_pointer=false;result=1;}
        }else if(name=="EnableMouseInPointerForThread"){
            // ()：只對呼叫端執行緒啟用滑鼠的指標輸入。與 EnableMouseInPointer 共用同一個輸入橋接限制：程序已啟用時回 TRUE，
            // 否則（PT_MOUSE 封包尚未接上輸入路徑）回 ERROR_NOT_SUPPORTED，執行緒照常收到 WM_MOUSE* 訊息。
            if(bridge.mouse_in_pointer)result=1;else fail(50);
        }else if(name=="RegisterPointerDeviceNotifications"){
            if(!gui_.windows.contains(arg(0)))fail(1400);
            else {
                prepare_input_backend();poll_dinput();
                bridge.registrations[arg(0)]=arg(1)!=0;
                result=1;
            }
        }else if(name=="GetPointerDevices"){
            prepare_input_backend();poll_dinput();
            const auto count=static_cast<std::uint32_t>(std::count_if(bridge.devices.begin(),bridge.devices.end(),[](const auto& item){return item.second.attached;}));
            const auto error=write_counted_array(memory,arg(0),arg(1),count,x86_?1064:1080,[&](auto output){
                for(const auto& [handle,device]:bridge.devices){
                    if(!device.attached)continue;
                    const auto bytes=device_bytes(device,handle,x86_);
                    std::ranges::copy(bytes,output.begin());
                    output=output.subspan(bytes.size());
                }
            });
            if(error)fail(error);else result=1;
        }else if(name=="GetPointerDevice" || name=="GetPointerDeviceRects" ||
                 name=="GetPointerDeviceProperties" || name=="GetPointerDeviceCursors"){
            prepare_input_backend();poll_dinput();
            const auto found=bridge.devices.find(arg(0));
            if(found==bridge.devices.end() || !found->second.attached)fail(6);
            else if(!arg(1))fail(87);
            else if(name=="GetPointerDevice"){
                memory.write(GuestAddress{arg(1)},device_bytes(found->second,arg(0),x86_));result=1;
            }else if(name=="GetPointerDeviceRects"){
                if(!arg(2))fail(87);
                else {
                    memory.check(GuestAddress{arg(1)},16,Access::Write);memory.check(GuestAddress{arg(2)},16,Access::Write);
                    const auto display=pointer_screen(gui_monitors(),found->second.monitor);
                    const auto physical=physical_bounds(found->second.device,display);
                    for(unsigned i=0;i<4;++i){
                        memory.store(GuestAddress{arg(1)+i*4},32,std::bit_cast<std::uint32_t>(physical[i]));
                        memory.store(GuestAddress{arg(2)+i*4},32,std::bit_cast<std::uint32_t>(display[i]));
                    }
                    result=1;
                }
            }else if(name=="GetPointerDeviceCursors"){
                const auto& device=found->second;
                const auto count=device.device.max_contacts*device.cursors_per_contact();
                const auto error=write_counted_array(memory,arg(1),arg(2),count,8,[&](auto bytes){
                    for(unsigned i=0;i<count;++i){
                        put(bytes,i*8,device.first_cursor()+i);
                        const auto kind=device.device.type<=2 ? 1U+i%device.cursors_per_contact() : 0U;
                        put(bytes,i*8+4,kind);
                    }
                });
                if(error)fail(error);else result=1;
            }else {
                const auto list=device_properties(found->second,pointer_screen(gui_monitors(),found->second.monitor));
                const auto error=write_counted_array(memory,arg(1),arg(2),static_cast<std::uint32_t>(list.size()),28,[&](auto bytes){
                    for(const auto& property:list){
                        put(bytes,0,std::bit_cast<std::uint32_t>(property.logical_min));
                        put(bytes,4,std::bit_cast<std::uint32_t>(property.logical_max));
                        put(bytes,8,std::bit_cast<std::uint32_t>(property.physical_min));
                        put(bytes,12,std::bit_cast<std::uint32_t>(property.physical_max));
                        put(bytes,16,property.unit);put(bytes,20,property.exponent);
                        put(bytes,24,property.page,2);put(bytes,26,property.usage,2);
                        bytes=bytes.subspan(28);
                    }
                });
                if(error)fail(error);else result=1;
            }
        }else if(name=="GetCurrentInputMessageSource" || name=="GetCIMSSM"){
            const auto source=input_message_source(name=="GetCIMSSM");
            if(!arg(0) || !source)fail(87);
            else {memory.check(GuestAddress{arg(0)},8,Access::Write);memory.store(GuestAddress{arg(0)},32,(*source)[0]);memory.store(GuestAddress{arg(0)+4},32,(*source)[1]);result=1;}
        }else {
            const auto id=static_cast<std::uint32_t>(arg(0));
            const bool native_list=name=="NtUserGetPointerInfoList";
            const bool skip=name=="SkipPointerFrameMessages";
            const auto delivered=bridge.delivered.find(threads_.current);
            const auto message=delivered==bridge.delivered.end()?bridge.packets.end():bridge.packets.find(delivered->second);
            const auto* packet=message==bridge.packets.end()?nullptr:&message->second.pointer();
            const auto active=bridge.current.find(id);
            const auto requested_type=native_list ? static_cast<std::uint32_t>(arg(1)) :
                name.find("PenInfo")!=name.npos ? 3U : name.find("TouchInfo")!=name.npos ? 2U : 1U;
            const auto stride=pointer_record_size(requested_type,x86_);
            if(native_list && (!stride || arg(4)!=stride || arg(2) || arg(3))){
                fail(87);arg.return_to(state,0);return {};
            }
            if(native_list){
                if(!arg(5) || !arg(6)){fail(998);arg.return_to(state,0);return {};}
                memory.check(GuestAddress{arg(5)},4,Access::Write);
                memory.check(GuestAddress{arg(6)},4,Access::Write);
                if(arg(7) && memory.load(GuestAddress{arg(5)},32) && memory.load(GuestAddress{arg(6)},32))
                    memory.check(GuestAddress{arg(7)},stride,Access::Write);
            }
            if(!id || (!native_list && !skip && !arg(1)))fail(87);
            else if(name=="GetPointerType" || name=="GetPointerCursorId"){
                const auto* info=packet && packet->id==id ? packet : active!=bridge.current.end()?&active->second:nullptr;
                if(!info)fail(87);
                else {
                    const auto& device=bridge.devices.at(info->device);
                    const auto cursor=device.first_cursor()+info->sample.contact*device.cursors_per_contact()+
                        (device.device.has_eraser && (info->sample.eraser || info->sample.inverted)?1U:0U);
                    memory.store(GuestAddress{arg(1)},32,name=="GetPointerType"?type(device.device):cursor);
                    result=1;
                }
            }else if(!packet || packet->id!=id){
                fail(native_list?87U:active!=bridge.current.end() && active->second.thread!=threads_.current?5U:232U);
            }else if(packet->thread!=threads_.current)fail(5);
            else if(skip){
                const auto frame=message->second.frame;
                std::erase_if(gui_.queue,[&](const GuiMessage& queued){
                    if(queued.thread!=threads_.current || !queued.pointer_packet)return false;
                    const auto found=bridge.packets.find(queued.pointer_packet);
                    if(found==bridge.packets.end() || found->second.frame!=frame ||
                       found->second.pointer().window!=packet->window)return false;
                    // PM_NOREMOVE 也能查詢目前封包，保留其資料到下一次取訊息。
                    if(found!=message)bridge.packets.erase(found);
                    return true;
                });
                result=1;
            }
            else if(name=="GetRawPointerDeviceData"){
                // (pointerId, historyCount, propertiesCount, properties, values)：history 只有目前一筆，寫入第一列；
                // 每個 property 以 usage page／usage 對應裝置回報的屬性，裝置不支援者為 ERROR_INVALID_PARAMETER。
                const auto properties=static_cast<std::uint32_t>(arg(2));
                const auto& device=bridge.devices.at(packet->device);
                const auto list=device_properties(device,pointer_screen(gui_monitors(),device.monitor));
                if(arg(1)!=1 || !properties || properties>64 || !arg(3) || !arg(4))fail(87);
                else {
                    std::vector<std::uint8_t> values(std::size_t{properties}*4);bool valid=true;
                    for(std::uint32_t i=0;i<properties && valid;++i){
                        const auto page=static_cast<std::uint16_t>(memory.load(GuestAddress{arg(3)+i*28U+24},16)),usage=static_cast<std::uint16_t>(memory.load(GuestAddress{arg(3)+i*28U+26},16));
                        valid=std::any_of(list.begin(),list.end(),[&](const auto& p){return p.page==page && p.usage==usage;});
                        if(valid)put(values,i*4,std::bit_cast<std::uint32_t>(raw_property(*packet,page,usage)));
                    }
                    if(!valid)fail(87);else {memory.write(GuestAddress{arg(4)},values);result=1;}
                }
            }
            else {
                const auto& device=bridge.devices.at(packet->device);
                const bool frame=native_list || name.starts_with("GetPointerFrame");
                const bool history=native_list || name.ends_with("History");
                const auto rows=history?arg(native_list?5:1):0;
                const auto columns=frame?arg(native_list?6:history?2:1):0;
                const auto buffer=arg(native_list?7:1+unsigned(frame)+unsigned(history));
                if((history && !rows) || (frame && !columns))fail(87);
                else if(!native_list && requested_type!=1 && requested_type!=type(device.device))fail(1629);
                else {
                    if(rows)memory.check(GuestAddress{rows},4,Access::Write);
                    if(columns)memory.check(GuestAddress{columns},4,Access::Write);
                    const auto row_capacity=rows?memory.load(GuestAddress{rows},32):1U;
                    const auto column_capacity=columns?memory.load(GuestAddress{columns},32):1U;
                    const auto& snapshot=*message->second.frame;
                    const auto total=frame?static_cast<std::uint32_t>(std::count_if(snapshot.begin(),snapshot.end(),
                        [&](const auto& item){return item.window==packet->window;})):1U;
                    const auto available=row_capacity ? std::min<std::uint64_t>(total,column_capacity) : 0;
                    const bool too_small=buffer && !native_list && column_capacity<total;
                    if(!buffer && (row_capacity && column_capacity))fail(87);
                    else {
                        if(buffer && available && !too_small){
                            memory.check(GuestAddress{buffer},available*stride,Access::Write);
                            auto bytes=pointer_record(*packet,device,requested_type,x86_);
                            bytes.reserve(available*stride);
                            for(const auto& other:snapshot){
                                if(bytes.size()==available*stride)break;
                                if(other.id==id || other.window!=packet->window)continue;
                                auto record=pointer_record(other,device,requested_type,x86_);
                                bytes.insert(bytes.end(),record.begin(),record.end());
                            }
                            memory.write(GuestAddress{buffer},bytes);
                        }
                        if(rows)memory.store(GuestAddress{rows},32,1);
                        if(columns)memory.store(GuestAddress{columns},32,total);
                        if(too_small)fail(122);else result=1;
                    }
                }
            }
        }
    }catch(const MemoryFault&){fail(998);}catch(const std::invalid_argument&){fail(87);}catch(const std::bad_alloc&){fail(8);}
    arg.return_to(state,result);return {};
}
}
