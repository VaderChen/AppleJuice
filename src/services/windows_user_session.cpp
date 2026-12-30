#include "ansi_codepage.hpp"
#include "gui_cursor_bounds.hpp"
#include "gui_input_block.hpp"
#include "x64arm/windows_services.hpp"
#include "x64arm/windows_keyboard.hpp"
#include "x64arm/windows_pointer.hpp"
#include "x64arm/unicode.hpp"
#include <algorithm>
#include <bit>

namespace x64arm {
// LockWindowUpdate、ActivateKeyboardLayout 與觸控注入：共用 GUI 狀態、輸入佇列與 WM_POINTER 管線。
namespace {
// 注入觸控裝置的固定識別；不對應任何宿主硬體。
constexpr input::Guid injected_touch_device{'x','6','4','a','r','m','-','t','o','u','c','h','-','i','n','j'};
// CreateSyntheticPointerDevice 的識別：固定前綴加上裝置控制代碼。
input::Guid synthetic_identity(std::uint64_t handle){
    input::Guid id{'x','6','4','a','r','m','-','s','y','n'};for(unsigned i=0;i<6;++i)id[10+i]=static_cast<std::uint8_t>(handle>>(i*8));return id;
}
struct InjectionTime {
    PointerDeviceState::Clock clock;
    std::uint64_t ticks;
};
std::uint32_t injection_time(const PointerDeviceState& device,std::uint32_t milliseconds,
                             std::uint64_t counter,std::uint64_t now,InjectionTime& time){
    using Clock=PointerDeviceState::Clock;
    if((milliseconds && counter) || counter>now)return 87;
    time={Clock::System,now};
    if(milliseconds){
        const auto now_ms=now/10000;
        const auto age=static_cast<std::uint32_t>(now_ms)-milliseconds;
        if(age>INT32_MAX || age>now_ms)return 87;
        time={Clock::Milliseconds,(now_ms-age)*10000};
    }else if(counter)time={Clock::PerformanceCounter,counter};
    if(device.injection_clock==Clock::System)return 0;
    if(time.clock!=device.injection_clock || time.ticks<device.injection_ticks)return 87;
    // 效能計數器以 0.1 毫秒為一個注入時段，毫秒時間戳必須至少前進一格。
    const auto quantum=time.clock==Clock::PerformanceCounter?1000U:10000U;
    return time.ticks/quantum==device.injection_ticks/quantum?21U:0U;
}
}
// 系統預設、宿主輸入法與本程序載入的配置；GetKeyboardLayoutList、Activate／Load／Unload 共用同一份清單。
std::vector<std::uint64_t> WindowsServices::keyboard_layouts() const {
    std::vector<std::uint64_t> layouts{0x04090409};
    const auto add=[&](std::uint64_t layout){if(std::find(layouts.begin(),layouts.end(),layout)==layouts.end())layouts.push_back(layout);};
    if(native_gui_)for(const auto& method:native_input_methods())add(method.layout);
    for(const auto& layout:gui_.loaded_keyboard_layouts)add(layout.first);
    return layouts;
}
std::span<const WindowsServiceDescriptor> user_session_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        {"user32.dll","LockWindowUpdate",1},{"user32.dll","ActivateKeyboardLayout",2},{"user32.dll","LoadKeyboardLayoutA",2},{"user32.dll","LoadKeyboardLayoutW",2},{"user32.dll","UnloadKeyboardLayout",1},
        {"user32.dll","LoadKeyboardLayoutEx",3},{"win32u.dll","NtUserLoadKeyboardLayoutEx",8},
        {"user32.dll","InitializeTouchInjection",2},{"user32.dll","InjectTouchInput",2},
        {"user32.dll","CreateSyntheticPointerDevice",3,0,0,7},{"user32.dll","InjectSyntheticPointerInput",3,0,0,4},{"user32.dll","DestroySyntheticPointerDevice",1},
        {"win32u.dll","NtUserInitializePointerDeviceInjection",5,0,0,11},{"win32u.dll","NtUserRemoveInjectionDevice",1},
        // 輸入封鎖、工作站／登入程序登記與相容入口（user32_session_misc.inc）。
        {"user32.dll","BlockInput",1},{"user32.dll","DrawAnimatedRects",4},{"user32.dll","SetDebugErrorLevel",1},{"user32.dll","RegisterSystemThread",2},{"user32.dll","LoadLocalFonts",0},
        {"user32.dll","GetAppCompatFlags",1},{"user32.dll","WINNLSGetIMEHotkey",1},{"user32.dll","RegisterLogonProcess",2},{"user32.dll","RegisterServicesProcess",1},
        {"user32.dll","SetLogonNotifyWindow",2},{"user32.dll","SetWindowStationUser",2},{"user32.dll","LockWindowStation",1},{"user32.dll","UnlockWindowStation",1},
        {"user32.dll","RegisterUserApiHook",2},{"user32.dll","UnregisterUserApiHook",0},{"user32.dll","RegisterTasklist",1},{"user32.dll","IsWindowRedirectedForPrint",1},
        {"user32.dll","User32InitializeImmEntryTable",1},{"user32.dll","UserClientDllInitialize",3},{"user32.dll","SetDeskWallpaper",1},{"user32.dll","DdeGetQualityOfService",3},
        {"user32.dll","GetInputDesktop",0}
    };return table;
}
bool WindowsServices::window_update_locked(std::uint64_t handle)const{
    for(unsigned depth=0;handle && depth<256;++depth){
        if(handle==gui_.update_lock)return true;const auto found=gui_.windows.find(handle);if(found==gui_.windows.end())return false;handle=found->second.parent;
    }
    return false;
}
std::uint64_t WindowsServices::selected_keyboard_layout(std::uint64_t thread)const{
    if(const auto found=gui_.thread_keyboard_layouts.find(thread);found!=gui_.thread_keyboard_layouts.end())return found->second;
    return gui_.process_keyboard_layout;
}
std::optional<std::uint32_t> WindowsServices::invoke_user_session(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const auto symbol=service.symbol;
    const auto u32=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
    std::uint64_t result=0;const auto fail=[&](std::uint32_t error){last_error_=error;result=0;};
    // InjectTouchInput 與 InjectSyntheticPointerInput 共用：驗證 POINTER_TOUCH_INFO／POINTER_PEN_INFO 後送入同一條 WM_POINTER 管線。
    // stride 是每個元素大小，header 是 POINTER_INFO 在元素內的偏移（POINTER_TYPE_INFO 的聯集在 8）。
    const auto inject_pointer=[&](PointerDeviceState& entry,std::uint64_t base,std::uint32_t count,unsigned stride,unsigned header,std::uint32_t pointer_type)->bool{
        const bool pen=pointer_type==3;const unsigned info=header+(x86_?88U:96U),points=header+(x86_?24U:32U);
        if(!count || count>entry.device.max_contacts || !base){fail(87);return false;}
        memory.check(GuestAddress{base},std::size_t{stride}*count,Access::Read);
        if(!interactive_station()){fail(5);return false;}
        InjectionTime time{};
        const auto clock_error=injection_time(entry,static_cast<std::uint32_t>(memory.load(GuestAddress{base+points+32},32)),
            memory.load(GuestAddress{base+points+48},64),runtime_.clock_ticks,time);
        if(clock_error){fail(clock_error);return false;}
        std::vector<input::PointerSample> samples;std::vector<std::uint32_t> seen;const auto& rect=entry.device.logical_rectangle;
        auto contacts=entry.injected_contacts;
        std::array<bool,256> used{};
        for(const auto& item:contacts)used[item.second]=true;
        std::vector<std::uint32_t> ended;
        bool invalid_lift=false;
        for(std::uint32_t i=0;i<count;++i){
            const auto at=base+std::uint64_t{i}*stride;const auto load=[&](unsigned offset){return static_cast<std::uint32_t>(memory.load(GuestAddress{at+offset},32));};
            const auto id=load(header+4),flags=load(header+12);
            const bool down=flags&0x10000U,update=flags&0x20000U,up=flags&0x40000U,range=flags&2U,contact=flags&4U,canceled=flags&0x8000U;
            // DOWN 須帶 INRANGE|INCONTACT，UP 可回到懸停，單獨 UPDATE 可離開懸停。
            bool valid=load(header)==pointer_type && (!header || load(0)==pointer_type) && std::find(seen.begin(),seen.end(),id)==seen.end() &&
                (int(down)+int(update)+int(up))==1 && (!down || (range && contact && !canceled)) && !(flags&~0x7fe1f7U) &&
                (!contact || range) && (!up || !contact);
            auto slot=contacts.find(id);
            if(slot==contacts.end()){
                if(!range || up || (contact && !down) || contacts.size()>=entry.device.max_contacts){fail(87);return false;}
                const auto free_slot=static_cast<std::uint32_t>(std::find(used.begin(),used.end(),false)-used.begin());
                used[free_slot]=true;
                slot=contacts.emplace(id,free_slot).first;
            }else{
                const auto previous=pointer_input_->current.find(entry.starting_id+slot->second);
                const bool was_down=previous!=pointer_input_->current.end() && previous->second.sample.in_contact;
                if((down && was_down) || (up && !was_down) || (update && contact!=was_down))valid=false;
            }
            input::PointerSample sample;sample.device=entry.device.device;sample.contact=slot->second;
            sample.x=std::bit_cast<std::int32_t>(load(points));sample.y=std::bit_cast<std::int32_t>(load(points+4));
            if(!pen && up && valid){
                const auto previous=pointer_input_->current.find(entry.starting_id+slot->second);
                if(previous!=pointer_input_->current.end() && (previous->second.sample.x!=sample.x || previous->second.sample.y!=sample.y))
                    invalid_lift=true;
            }
            if(sample.x<rect[0] || sample.y<rect[1] || sample.x>rect[2] || sample.y>rect[3])valid=false;
            sample.in_range=range && !canceled;sample.in_contact=contact && !canceled;sample.canceled=canceled;
            const auto mask=load(info+4);sample.mask=mask;
            if(pen){
                // POINTER_PEN_INFO：penFlags（BARREL、INVERTED、ERASER）、penMask（PRESSURE、ROTATION、TILT_X、TILT_Y）。
                const auto pen_flags=load(info);sample.barrel=pen_flags&1U;sample.inverted=pen_flags&2U;sample.eraser=pen_flags&4U;
                if((pen_flags&~7U) || (mask&~15U))valid=false;
                if(mask&1U)sample.pressure=load(info+8);if(mask&2U)sample.rotation=load(info+12);
                if(mask&4U)sample.tilt_x=std::bit_cast<std::int32_t>(load(info+16));if(mask&8U)sample.tilt_y=std::bit_cast<std::int32_t>(load(info+20));
            }else {
                // POINTER_TOUCH_INFO：touchMask（CONTACTAREA、ORIENTATION、PRESSURE）；rcContact@8、orientation@40、pressure@44。
                if(load(info) || (mask&~7U))valid=false;
                if(mask&4U)sample.pressure=load(info+44);if(mask&2U)sample.rotation=load(info+40);
                if(mask&1U){
                    for(unsigned j=0;j<4;++j)sample.contact_rectangle[j]=std::bit_cast<std::int32_t>(load(info+8+j*4));
                    if(sample.contact_rectangle[0]>sample.contact_rectangle[2] || sample.contact_rectangle[1]>sample.contact_rectangle[3])valid=false;
                }
            }
            if(sample.pressure>1024 || sample.rotation>359 || sample.tilt_x<-90 || sample.tilt_x>90 || sample.tilt_y<-90 || sample.tilt_y>90)valid=false;
            if(!valid){fail(87);return false;}
            if(!sample.in_range)ended.push_back(id);
            seen.push_back(id);samples.push_back(sample);
        }
        if(invalid_lift){
            // 觸控在不同座標抬起時，取消裝置上所有接觸，沿用各接觸上一幀的位置。
            samples.clear();
            for(const auto& item:pointer_input_->current){
                if(item.second.sample.device!=entry.device.device)continue;
                auto sample=item.second.sample;
                sample.in_range=sample.in_contact=false;
                sample.canceled=true;
                samples.push_back(sample);
            }
            deliver_pointer_frame(samples,time.ticks);
            entry.injected_contacts.clear();
            entry.injection_clock=PointerDeviceState::Clock::System;
            fail(87);return false;
        }
        deliver_pointer_frame(samples,time.ticks);
        for(const auto id:ended)contacts.erase(id);
        entry.injected_contacts=std::move(contacts);
        entry.injection_clock=entry.injected_contacts.empty()?PointerDeviceState::Clock::System:time.clock;
        entry.injection_ticks=time.ticks;
        return true;
    };
    // 重新初始化觸控注入與 DestroySyntheticPointerDevice 共用：移除裝置與其接觸點，佇列中的封包一併撤回，之後的查詢不再引用已刪除的裝置。
    const auto retire_pointer_device=[&](std::uint64_t handle){
        auto& bridge=*pointer_input_;const auto found=bridge.devices.find(handle);if(found==bridge.devices.end())return;
        std::erase_if(bridge.current,[&](const auto& item){return item.second.device==handle;});
        std::erase_if(bridge.packets,[&](const auto& item){return item.second.pointer().device==handle;});
        std::erase_if(bridge.delivered,[&](const auto& item){return !bridge.packets.contains(item.second);});
        std::erase_if(gui_.queue,[&](const auto& message){return message.pointer_packet && !bridge.packets.contains(message.pointer_packet);});
        if(found->second.in_range)notify_pointer_devices(0x23a,handle,0);
        notify_pointer_devices(0x238,handle,2);
        const auto identity=bridge.identities.find(found->second.device.device);
        if(identity!=bridge.identities.end() && identity->second==handle)bridge.identities.erase(identity);
        bridge.devices.erase(found);
    };
    try{
#include "user32_session_misc.inc"
        if(symbol=="LockWindowUpdate"){
            if(!arg(0)){
                // 解除鎖定：重新呈現整個視窗樹，並讓客體重新繪製被擋下的內容。
                const auto locked=gui_.update_lock;if(!locked){arg.return_to(state,0);return std::nullopt;}
                gui_.update_lock=0;
                if(gui_.windows.contains(locked)){
                    std::vector<std::uint64_t> tree;
                    for(const auto& [handle,window]:gui_.windows){(void)window;std::uint64_t cursor=handle;for(unsigned depth=0;cursor && depth<256;++depth){if(cursor==locked){tree.push_back(handle);break;}cursor=gui_.windows.at(cursor).parent;if(cursor && !gui_.windows.contains(cursor))break;}}
                    for(const auto handle:tree){invalidate_window(handle,true);if(gui_.windows.at(handle).redraw)present_native_window(handle,gui_.windows.at(handle));}
                }
                result=1;
            }else {
                const auto found=gui_.windows.find(arg(0));
                if(found==gui_.windows.end())fail(1400);
                else if(gui_.update_lock && gui_.update_lock!=arg(0))fail(5); // 同時只允許鎖定一個視窗。
                else {gui_.update_lock=arg(0);result=1;}
            }
        }else if(symbol.starts_with("LoadKeyboardLayout") || symbol=="NtUserLoadKeyboardLayoutEx"){
            const bool native=symbol=="NtUserLoadKeyboardLayoutEx",extended=symbol=="LoadKeyboardLayoutEx";
            const auto previous=native?arg(4):extended?arg(0):0;
            const auto flags=u32(native?7:extended?2:1);
            std::u16string text;
            if(native){
                // 原生入口接收計數字串，Buffer 不必以 NUL 結尾。
                const auto descriptor=arg(5);
                if(!descriptor || memory.load(GuestAddress{descriptor},16)!=16 ||
                   memory.load(GuestAddress{descriptor+2},16)<16){fail(87);arg.return_to(state,0);return std::nullopt;}
                const auto buffer=memory.load(GuestAddress{descriptor+(x86_?4U:8U)},x86_?32:64);
                for(unsigned i=0;i<8;++i)text.push_back(static_cast<char16_t>(memory.load(GuestAddress{buffer+2*i},16)));
                // 客製鍵盤檔及表格需由鍵盤轉譯後端解析。
                if(arg(0) || u32(1) || u32(2) || arg(3)){fail(50);arg.return_to(state,0);return std::nullopt;}
            }else{
                if(extended && !previous){arg.return_to(state,0);return std::nullopt;}
                const auto buffer=arg(extended?1:0);
                if(buffer)text=symbol.ends_with('A')?ansi_to_utf16(read_ansi(memory,buffer,16)):read_utf16(memory,GuestAddress{buffer},16);
            }
            std::uint32_t identifier=0;bool valid=text.size()==8;
            for(const auto c:text){const int digit=c>=u'0' && c<=u'9'?c-u'0':c>=u'a' && c<=u'f'?c-u'a'+10:c>=u'A' && c<=u'F'?c-u'A'+10:-1;if(digit<0)valid=false;identifier=identifier*16+static_cast<unsigned>(digit<0?0:digit);}
            if(!valid || !(identifier&0xffffU)){fail(87);arg.return_to(state,0);return std::nullopt;}
            const std::uint32_t layout=native && u32(6)?u32(6):
                ((identifier>>28)==0xe && native_input_layout_supported(identifier))?identifier:
                ((identifier>>16)?(0xf000U|(identifier>>16))<<16|(identifier&0xffffU):(identifier&0xffffU)*0x10001U);
            auto& loaded=gui_.loaded_keyboard_layouts;
            const auto known=keyboard_layouts();
            if(previous && std::find(known.begin(),known.end(),previous)==known.end()){
                fail(87);arg.return_to(state,0);return std::nullopt;
            }
            if(std::find(known.begin(),known.end(),layout)==known.end())loaded.emplace_back(layout,identifier);
            if(previous && previous!=layout){
                std::erase_if(loaded,[&](const auto& item){return item.first==previous;});
                if(gui_.process_keyboard_layout==previous)gui_.process_keyboard_layout=layout;
                for(auto& item:gui_.thread_keyboard_layouts)if(item.second==previous)item.second=layout;
            }
            if(flags&1U)(void)nested_service(state,memory,"user32.dll","ActivateKeyboardLayout",{layout,flags&0x108U}); // KLF_ACTIVATE
            result=layout;
        }else if(symbol=="UnloadKeyboardLayout"){
            const auto mask=x86_?UINT64_C(0xffffffff):UINT64_MAX;const auto layout=arg(0)&mask;
            const auto known=keyboard_layouts();
            if(std::find(known.begin(),known.end(),layout)==known.end())fail(87);
            else{
                // 系統與宿主輸入法的配置一直存在；只卸載本程序載入的配置，並還原已選用它的執行緒。
                std::erase_if(gui_.loaded_keyboard_layouts,[&](const auto& item){return item.first==layout;});
                if(gui_.process_keyboard_layout==layout)gui_.process_keyboard_layout=0;
                std::erase_if(gui_.thread_keyboard_layouts,[&](const auto& item){return item.second==layout;});
                result=1;
            }
        }else if(symbol=="ActivateKeyboardLayout"){
            const auto flags=u32(1);
            if(flags&~(0x8U|0x100U|0x10000U|0x40000000U)){fail(87);arg.return_to(state,0);return std::nullopt;} // KLF_REORDER、SETFORPROCESS、SHIFTLOCK、RESET
            const auto layouts=keyboard_layouts();
            auto current=selected_keyboard_layout(threads_.current);
            if(!current){current=0x04090409;if(native_gui_)for(const auto& method:native_input_methods())if(method.current){current=method.layout;break;}}
            const auto mask=x86_?UINT64_C(0xffffffff):UINT64_MAX;auto target=arg(0)&mask;
            const auto position=std::find(layouts.begin(),layouts.end(),current);const auto index=position==layouts.end()?0:static_cast<std::size_t>(position-layouts.begin());
            if(target==1)target=layouts[(index+1)%layouts.size()];                      // HKL_NEXT
            else if(target==0)target=layouts[(index+layouts.size()-1)%layouts.size()];   // HKL_PREV
            if(std::find(layouts.begin(),layouts.end(),target)==layouts.end()){fail(87);arg.return_to(state,0);return std::nullopt;}
            if(flags&0x100U){gui_.process_keyboard_layout=target;gui_.thread_keyboard_layouts.clear();} // KLF_SETFORPROCESS
            else gui_.thread_keyboard_layouts[threads_.current]=target;
            result=current;
            if(target!=current && gui_.focus && gui_.windows.contains(gui_.focus) && gui_.windows.at(gui_.focus).thread==threads_.current){
                // 依 Windows 契約通知焦點視窗輸入語言已切換。
                GuiMessage message{gui_.focus,0,target,0x51};message.thread=threads_.current;enqueue_gui_message(std::move(message));
            }
        }else if(symbol=="InitializeTouchInjection" || symbol=="CreateSyntheticPointerDevice" ||
                 symbol=="NtUserInitializePointerDeviceInjection"){
            const bool touch=symbol=="InitializeTouchInjection";
            const bool native=symbol=="NtUserInitializePointerDeviceInjection";
            const auto type=touch?2U:u32(0),count=u32(touch?0:1),mode=u32(touch?1:native?3:2);
            const auto monitor=native?arg(2):0;
            const auto output=native?arg(4):0;
            const auto& monitors=gui_monitors();
            if((type!=2 && type!=3) || !count || count>(type==2?256U:1U) || mode<1 || mode>3)fail(87);
            else if(monitor>monitors.size())fail(1461);
            else if(native && !output)fail(998);
            else {
                if(native)memory.check(GuestAddress{output},x86_?4:8,Access::Write);
                if(!pointer_input_)pointer_input_=std::make_shared<PointerInputState>();
                auto& bridge=*pointer_input_;
                const auto existing=bridge.identities.find(injected_touch_device);
                const auto retiring=touch && existing!=bridge.identities.end()?existing->second:0;
                const auto start=bridge.allocate_ids(count,retiring);
                if(!start)fail(8);
                else {
                    const auto handle=runtime_.allocate_wait_handle();
                    input::PointerDevice device;
                    device.device=touch?injected_touch_device:synthetic_identity(handle);
                    device.type=type==2?3U:2U;
                    device.name=touch?"Touch Injection":type==2?"Synthetic Touch":"Synthetic Pen";
                    device.has_eraser=type==3;
                    device.max_contacts=static_cast<std::uint16_t>(count);
                    const auto screen=monitor?monitors[monitor-1].rect:gui_virtual_screen_bounds(monitors);
                    device.logical_rectangle={screen[0],screen[1],screen[2]-1,screen[3]-1};
                    PointerDeviceState entry{std::move(device),true,false,*start,true};
                    entry.monitor=monitor?monitor:monitors.size()==1?1U:0U;
                    entry.synthetic_type=touch?0:type;
                    const auto inserted=bridge.devices.emplace(handle,std::move(entry)).first;
                    try {bridge.identities.insert_or_assign(inserted->second.device.device,handle);}
                    catch(...){bridge.devices.erase(inserted);throw;}
                    if(retiring)retire_pointer_device(retiring);
                    if(touch)touch_injection_feedback_=mode;
                    if(native)memory.store(GuestAddress{output},x86_?32:64,handle);
                    notify_pointer_devices(0x238,handle,1);
                    result=touch || native?1:handle;
                }
            }
        }else if(symbol=="InjectTouchInput"){
            const auto device=pointer_input_?pointer_input_->identities.find(injected_touch_device):std::map<input::Guid,std::uint64_t>::iterator{};
            if(!pointer_input_ || device==pointer_input_->identities.end()){fail(21);arg.return_to(state,0);return std::nullopt;} // ERROR_NOT_READY
            if(inject_pointer(pointer_input_->devices.at(device->second),arg(1),u32(0),x86_?136U:144U,0,2))result=1;
        }else if(symbol=="InjectSyntheticPointerInput" || symbol=="DestroySyntheticPointerDevice" || symbol=="NtUserRemoveInjectionDevice"){
            const auto found=pointer_input_?pointer_input_->devices.find(arg(0)):std::map<std::uint64_t,PointerDeviceState>::iterator{};
            const bool valid=pointer_input_ && found!=pointer_input_->devices.end() && found->second.synthetic_type;
            if(symbol!="InjectSyntheticPointerInput"){
                if(valid){retire_pointer_device(arg(0));result=symbol=="NtUserRemoveInjectionDevice";}
                else if(symbol=="NtUserRemoveInjectionDevice")fail(6);
            }else if(!valid)fail(6);
            else if(inject_pointer(found->second,arg(1),u32(2),x86_?144U:152U,8,found->second.synthetic_type))result=1;
        }else throw HostCallFault("未知的使用者工作階段入口");
    }catch(const MemoryFault&){fail(998);}catch(const std::bad_alloc&){fail(8);}
    arg.return_to(state,result);return std::nullopt;
}
}
