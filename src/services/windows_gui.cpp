#include "dwm_thumbnails.hpp"
#include "idle_cost.hpp"
#include "ansi_codepage.hpp"
#include "gui_message_contract.hpp"
#include "gui_window_menu.hpp"
#include "gui_message_metadata.hpp"
#include "gui_cursor_bounds.hpp"
#include "service_callback_task.hpp"
#include "windows_input_layout.hpp"
#include "gui_input_block.hpp"
#include "x64arm/windows_services.hpp"
#include "gui_edit_word_break.hpp"
#include "windows_icm_store.hpp"
#include "gui_lifecycle_trace.hpp"
#include "gui_paint_region.hpp"
#include "x64arm/windows_geometry.hpp"
#include "x64arm/windows_window_state.hpp"
#include "x64arm/windows_gui_abi.hpp"
#include "x64arm/windows_icon.hpp"
#include "x64arm/windows_raw_input.hpp"
#include "x64arm/unicode.hpp"
#include "monotonic_clock.hpp"
#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdlib>
#include <cstdio>

namespace x64arm::detail {void peek_idle_invalidate() noexcept;}
namespace x64arm {
std::uint64_t gui_expand_short_window(const GuiState& gui,std::uint64_t handle){
    if(!handle || handle>=0xffff || gui.windows.contains(handle))return handle;
    std::uint64_t found=0;
    for(const auto& [window,state]:gui.windows){(void)state;if((window&0xffffU)==handle){if(found)return handle;found=window;}}
    return found?found:handle;
}

namespace {
std::uint64_t automation_raw_device(const RawInputState& state,bool keyboard){
    // 視窗自動化模擬已列舉的系統鍵鼠；SendInput 仍由它自己的服務決定封包來源。
    static const auto keyboard_id=input::keyboard().instance;
    static const auto mouse_id=input::mouse().instance;
    const auto found=state.identities.find(keyboard?keyboard_id:mouse_id);
    return found==state.identities.end()?0:found->second;
}

// 僅在診斷模式量測各段，保留共用 GUI pump 的既有順序及等待契約。
class GuiPumpTrace {
    using Clock=std::chrono::steady_clock;
    std::uint64_t process_;
    bool enabled_;
    const char* stage_{"cursor_animation"};
    Clock::time_point begin_{};
    idle_cost::Lap cost_{"gui","cursor_animation"}; // X64ARM_TRACE_IDLE_COST：各階段累計耗時（見 idle_cost.hpp）
    static bool enabled() {
        static const bool value=[] {const auto* setting=std::getenv("X64ARM_TRACE_GUI_POLL");
            return setting && *setting && std::string_view(setting)!="0";}();
        return value;
    }
    void finish(Clock::time_point end) const {
        const auto elapsed=end-begin_;
        if(elapsed<std::chrono::milliseconds(5))return;
        const auto duration=std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count();
        const auto wall=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        std::fprintf(stderr,"[gui-pump] guest_pid=%llu stage=%s begin_us=%lld end_us=%lld duration_us=%lld\n",
            static_cast<unsigned long long>(process_),stage_,static_cast<long long>(wall-duration),
            static_cast<long long>(wall),static_cast<long long>(duration));
    }
public:
    explicit GuiPumpTrace(std::uint64_t process):process_(process),enabled_(enabled()) {
        if(enabled_)begin_=Clock::now();
    }
    void next(const char* stage) {
        cost_.next(stage);
        if(!enabled_)return;
        const auto now=Clock::now();finish(now);begin_=now;stage_=stage;
    }
    ~GuiPumpTrace() {if(enabled_)finish(Clock::now());}
};
constexpr std::array<std::u16string_view,26> stock_classes{u"button",u"static",u"edit",u"listbox",u"combobox",u"systreeview32",u"syslistview32",u"toolbarwindow32",u"msctls_statusbar32",u"rebarwindow32",u"scrollbar",u"msctls_progress32",u"comboboxex32",u"msctls_updown32",u"mdiclient",u"syslink",u"msctls_trackbar32",u"ime",u"systabcontrol32",u"tooltips_class32",u"sysheader32",u"sysdatetimepick32",u"sysmonthcal32",u"richedit",u"richedit20a",u"richedit20w"};
constexpr std::uint64_t stock_base=windows_address_layout::x64.callbacks+0x100;
constexpr std::uint64_t stock_base_x86=windows_address_layout::x86.callbacks+0x100;
void trace_gui_input(std::string_view filter,const char* stage,const GuiMessage& message,std::uint64_t thread,std::uint64_t ticks) {
    // 獨立輸入追蹤不關閉 resident 快速路徑；預設只記按鍵入列，all 另記滑鼠及取出／派送。
    // unix_ms 與宿主事件時間軸對齊；all 的追蹤輸出成本須與正式效能量測分開。
    static const auto* standalone=std::getenv("X64ARM_TRACE_GUI_INPUT");
    static const bool all=standalone && std::string_view(standalone)=="all";
    const bool keyboard=message.message>=0x100 && message.message<=0x107;
    const bool mouse=(message.message>=0x200 && message.message<=0x20e) || (message.message>=0xa0 && message.message<=0xad);
    if((!standalone && filter.find("GuiInput")==filter.npos) || (!keyboard && !(all && mouse)))return;
    if(standalone && !all && std::string_view(stage)!="enqueue")return;
    const auto unix_ms=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    std::fprintf(stderr,"[gui-input] stage=%s unix_ms=%lld ticks=%llu thread=%llu hwnd=%llx message=%x key=%llx flags=%llx\n",stage,static_cast<long long>(unix_ms),
        static_cast<unsigned long long>(ticks),static_cast<unsigned long long>(thread),static_cast<unsigned long long>(message.window),
        message.message,static_cast<unsigned long long>(message.wparam),static_cast<unsigned long long>(message.lparam));
}
std::int32_t signed32(std::uint64_t value) { return std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(value)); }
constexpr std::uint64_t dc_base = 0x10000000;
}
void gui_write_message(GuestMemory& memory, std::uint64_t address, const GuiMessage& msg) {
    const bool x86=memory.execution_mode()==ExecutionMode::X86;const std::uint8_t bits=x86?32:64;
    memory.write(GuestAddress{address}, std::vector<std::uint8_t>(x86?28:48));
    memory.store(GuestAddress{address},bits,msg.window);memory.store(GuestAddress{address+(x86?4:8)},32,msg.message);
    memory.store(GuestAddress{address+(x86?8:16)},bits,msg.wparam);memory.store(GuestAddress{address+(x86?12:24)},bits,msg.lparam);
    memory.store(GuestAddress{address+(x86?16:32)},32,msg.queued_time);
    for(unsigned i=0;i<2;++i)memory.store(GuestAddress{address+(x86?20:36)+i*4},32,static_cast<std::uint32_t>(msg.queued_cursor[i]));
}
GuiMessage gui_read_message(const GuestMemory& memory, std::uint64_t address) {
    const bool x86=memory.execution_mode()==ExecutionMode::X86;const std::uint8_t bits=x86?32:64;
    memory.check(GuestAddress{address},x86?28:48,Access::Read);
    GuiMessage result{memory.load(GuestAddress{address},bits),memory.load(GuestAddress{address+(x86?8:16)},bits),memory.load(GuestAddress{address+(x86?12:24)},bits),static_cast<std::uint32_t>(memory.load(GuestAddress{address+(x86?4:8)},32))};
    result.queued_time=static_cast<std::uint32_t>(memory.load(GuestAddress{address+(x86?16:32)},32));
    for(unsigned i=0;i<2;++i)result.queued_cursor[i]=std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{address+(x86?20:36)+i*4},32)));
    return result;
}
void WindowsServices::post_gui_quit(std::uint64_t thread,std::uint32_t code){
    const auto previous=std::find_if(gui_.queue.begin(),gui_.queue.end(),[&](const GuiMessage& item){
        return item.queue_priority==gui_quit_priority && item.thread==thread;
    });
    if(previous!=gui_.queue.end())gui_.queue.erase(previous);
    GuiMessage message{0,code,0,18};
    message.thread=thread;
    message.queue_priority=gui_quit_priority;
    enqueue_gui_message(std::move(message));
}
void WindowsServices::enqueue_gui_message(GuiMessage message) {
    enqueue_gui_message(std::move(message),true);
}
void WindowsServices::enqueue_gui_message(GuiMessage message,bool update_cursor) {
    detail::peek_idle_invalidate(); // worker 的 PeekMessage 空閒快取：有新訊息入列即作廢
    if(message.queue_priority==1 && !message.input_order)message.input_order=gui_.next_input_order++;
    if(!message.injected)message.queued_time=static_cast<std::uint32_t>(runtime_.clock_ticks/10000);
    if(update_cursor){
        if(message.has_point && message.screen_point)gui_.pointer_position=message.point;
        else if(message.has_point && message.message>=0x200 && message.message<=0x20e && message.message!=0x20a && message.message!=0x20e){
            const auto origin=gui_client_origin(gui_,message.window);
            for(unsigned i=0;i<2;++i)gui_.pointer_position[i]=static_cast<std::int32_t>(std::clamp<std::int64_t>(origin[i]+message.point[i],INT32_MIN,INT32_MAX));
        }else if(!message.injected && native_gui_)if(const auto position=native_gui_->cursor_position())gui_.pointer_position=*position;
        message.queued_cursor=gui_.pointer_position;
    }
    trace_gui_input(trace_services_,"enqueue",message,threads_.current,runtime_.clock_ticks);
    if(!gui_.hooks.empty() && low_level_hook_owner(message)){message.hook_stage=1;message.hook_value=runtime_.clock_ticks;}
    // 滑鼠先經過可重入的 NCHITTEST／MOUSEACTIVATE；較晚的鍵盤已入列時，
    // 仍須將較早的滑鼠放回原順序，否則放開會被按鍵超越，拖曳尚未結束。
    const auto position=message.queue_priority==1?std::find_if(gui_.queue.begin(),gui_.queue.end(),[&](const auto& queued){return queued.queue_priority==1 && queued.input_order>message.input_order;}):gui_.queue.end();
    gui_.queue.insert(position,std::move(message));
}
void WindowsServices::remember_gui_message(GuestMemory& memory,const GuiMessage& message) {
    trace_gui_input(trace_services_,"peek",message,threads_.current,runtime_.clock_ticks);
    remember_pointer_message(message);
    if(message.ime && gui_.input_contexts.contains(message.ime_context))gui_.input_contexts.at(message.ime_context).data=*message.ime;
    auto& thread=threads_.items.at(threads_.current);
    store_gui_message_metadata(memory,thread,x86_,message);
    // GetCurrentInputMessageSource：入列時已標示來源者沿用；其餘原生輸入依訊息類別推得裝置，來源為硬體；非輸入訊息不可用。
    auto device=message.source_device,origin=message.source_origin;
    if(!device && message.queue_priority==1){const auto code=message.message;
        if(code>=0x100 && code<=0x109)device=1;else if((code>=0x200 && code<=0x20e) || (code>=0xa0 && code<=0xad))device=2;}
    thread.message_source_device=device;thread.message_source_origin=device?(origin?origin:std::uint8_t{1}):std::uint8_t{0};
}
std::uint64_t WindowsServices::stock_gui_proc(std::u16string_view name,bool wide) const {
    auto lower=std::u16string(name);for(auto& c:lower)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c+32);
    if(lower==u"richedit" && !runtime_.modules.contains("riched32.dll"))return 0;
    if((lower==u"richedit20a" || lower==u"richedit20w") && !runtime_.modules.contains("riched20.dll"))return 0;
    for(std::size_t i=0;i<stock_classes.size();++i)if(name.size()==stock_classes[i].size() && std::equal(name.begin(),name.end(),stock_classes[i].begin(),[](char16_t a,char16_t b){return (a>=u'A' && a<=u'Z'?a+32:a)==b;}))return callback_return_.value+0x100+(i*2+(wide?1:0))*16;return 0;
}
std::u16string_view WindowsServices::stock_gui_class(std::uint64_t proc){
    if(proc>=stock_base_x86 && proc<stock_base_x86+stock_classes.size()*32)proc=proc-stock_base_x86+stock_base;
    return proc>=stock_base && proc-stock_base<stock_classes.size()*32 && (proc-stock_base)%16==0?stock_classes[(proc-stock_base)/32]:std::u16string_view{};
}
GuiClass* WindowsServices::gui_class_record(std::u16string_view name,bool system){
    const auto equal=[](char16_t a,char16_t b){return (a>=u'A' && a<=u'Z'?a+32:a)==(b>=u'A' && b<=u'Z'?b+32:b);};
    for(auto& [key,record]:gui_.classes)if(key.size()==name.size() && std::equal(key.begin(),key.end(),name.begin(),equal))return &record;
    if(!system)return nullptr;
    const auto procedure=stock_gui_proc(name,true);if(!procedure)return nullptr;
    const std::u16string key(stock_gui_class(procedure));
    auto [found,inserted]=gui_.system_classes.try_emplace(key);
    if(inserted){found->second.procedure=procedure;found->second.atom=static_cast<std::uint16_t>(gui_.next_atom++);found->second.style=0x4000U;}
    return &found->second;
}
std::optional<std::uint64_t> WindowsServices::default_gui_control(GuestMemory& memory,const GuiMessage& message,bool){
    const auto found=gui_.windows.find(message.window);if(found==gui_.windows.end())return std::nullopt;
    const auto& window=found->second;const auto proc=window.procedure;
    if(window.mdi)return std::nullopt;
    if(proc && stock_gui_class(proc).empty() && proc!=resolve("user32.dll","DefWindowProcA").value && proc!=resolve("user32.dll","DefWindowProcW").value)return std::nullopt;
    if(message.message==0x10f){imm_default_result(message);return 0;}
    if(message.message==0x10d || message.message==0x10e)return 0;
    if(message.message==0xff){release_raw_input(message.lparam);return 0;}
    if(window.combo_owner && gui_control_class(window)==u"edit" && message.message==0x100 && (message.wparam==13 || message.wparam==27))return std::nullopt;
    if(edit_word_arrow(message) && (threads_.input_queue(threads_.current).keys[17]&0x80U) &&
       gui_control_class(window)==u"edit" && edit_word_break_procedure(window))return std::nullopt;
    if((window.calendar_owner || window.header_owner) && gui_control_class(window)==u"edit" && (message.message==8 || (message.message==0x100 && (message.wparam==13 || message.wparam==27))))return std::nullopt;
    if((gui_.clipboard_ole_object || gui_.clipboard_owner || !gui_.clipboard.empty()) && gui_control_class(window)==u"edit" &&
       ((message.message>=0x300 && message.message<=0x302) || (message.message==0x102 && (message.wparam==3 || message.wparam==22 || message.wparam==24))))return std::nullopt;
    if((gui_control_class(window)==u"rebarwindow32" || gui_control_class(window)==u"toolbarwindow32" || gui_control_class(window)==u"systabcontrol32") && message.message==0x4e)return std::nullopt;
    if(gui_control_class(window)==u"syslistview32" && (message.message==0x7b || message.message==0x205 || message.message==0x1030 || message.message==0x1051 || message.message==0x1005 || message.message==0x104b || message.message==0x102d || message.message==0x1073))return std::nullopt;
    if(gui_control_class(window)==u"scrollbar" && (message.message==0xe1 || message.message==0xe3 ||
       (message.message>=0xe9 && message.message<=0xeb)))return std::nullopt;
    if(gui_control_class(window)==u"button" && (message.message==0xf5 || message.message==0x202 || (message.message==0x101 && message.wparam==32)))return std::nullopt;
    if(gui_control_class(window)==u"systabcontrol32" && (message.message==0x1330 || message.message==0x201 || message.message==0x100))return std::nullopt;
    if(gui_control_class(window)==u"systreeview32" && (message.message==0x110b || message.message==0x10010 || message.message==0x1101 || message.message==0x1102 || message.message==0x110c || message.message==0x113e || message.message==0x1001a || message.message==0x1001b))return std::nullopt;
    if(gui_control_class(window)==u"sysdatetimepick32" || gui_control_class(window)==u"sysmonthcal32")return std::nullopt;
    if(gui_control_class(window)==u"tooltips_class32" || gui_control_class(window)==u"sysheader32" || (gui_control_class(window)==u"syslistview32" && message.message==0x4e))return std::nullopt;
    if(message.message==0x55 && message.lparam==4)return std::nullopt;
    if(gui_control_class(window)==u"msctls_statusbar32" && message.message==0x409)return std::nullopt;
    if(message.message==0x83 || message.message==0x81 || message.message==0x84 || message.message==0x86 || message.message==0x21 || message.message==6 || message.message==0xa1 || message.message==0xa3 || message.message==0x112 || message.message==0x10 || message.message==15 || message.message==0x47 || message.message==0x1f ||
       message.message==0x317 || message.message==0x318)return std::nullopt;
    return gui_control_message(memory,message,window.unicode);
}
// 可在協調者本地啟動的 DispatchMessage：訊息屬於這條執行緒的一般客體視窗，視窗程序是客體程式碼且編碼相同，直接呼叫一次就返回。
// 繪製（先送非工作區與背景清除）、系統選單、內建控制項、MDI、ANSI／Unicode 轉換、工具提示轉送與送出訊息的掛勾仍走完整路徑。
bool WindowsServices::local_dispatch_ready(const GuestState& state,const GuestMemory& memory,const GuiMessage& message,bool wide) const {
    if(message.message==15 || message.message==0x1000a)return false;
    if(message.message==0x113 && message.lparam)return local_callback_ready(state,memory,message.lparam);
    const auto found=gui_.windows.find(message.window);if(found==gui_.windows.end())return false;
    const auto& window=found->second;const auto procedure=window.procedure;
    if(window.thread!=threads_.current || window.builtin || window.mdi || window.mdi_child || window.modal || !window.control_class.empty() || window.unicode!=wide ||
       !procedure || handles(GuestAddress{procedure}) || !stock_gui_class(procedure).empty() || gui_procedure_references_.contains(procedure))return false;
    if(!gui_.hooks.empty() && (gui_hook_installed(4) || gui_hook_installed(12)))return false;
    if(std::any_of(gui_.windows.begin(),gui_.windows.end(),[](const auto& item){return bool(item.second.tooltip);}))return false;
    return local_callback_ready(state,memory,procedure);
}
std::optional<std::uint32_t> WindowsServices::invoke_stock_gui(GuestState& state,GuestMemory& memory){
    const auto cls=stock_gui_class(state.rip.value);const bool wide=((state.rip.value-stock_base)/16)%2!=0;const WindowsCall call(state,memory,4);
    const auto window=gui_.windows.find(call(0));
    if(window!=gui_.windows.end()){window->second.builtin=true;window->second.control_class=std::u16string(cls);}
    return invoke_gui(state,memory,{"user32.dll",wide?"DefWindowProcW":"DefWindowProcA",4});
}
void WindowsServices::enable_native_gui(const std::filesystem::path& snapshot) {
    if (!gui_.windows.empty()) throw HostCallFault("原生 GUI 必須在客體執行前設定");
    set_native_gui_backend(make_native_gui(snapshot));
}
void WindowsServices::set_native_gui_backend(std::shared_ptr<NativeGui> backend) {
    if (!gui_.windows.empty()) throw HostCallFault("原生 GUI 必須在客體執行前設定");
    native_gui_ = std::move(backend);
    gui_area_cached_ = {}; // 螢幕清單與工作區改向新後端查詢，不沿用初始化時的預設值。
    if(native_gui_)native_gui_->raw_input_policy(!raw_legacy_enabled(true),!raw_legacy_enabled(false),false);
}
void* WindowsServices::claim_graphics_view(std::uint64_t handle){
    if(!native_gui_)return nullptr;
    if(const auto found=gui_.windows.find(handle);found!=gui_.windows.end() && !found->second.graphics_target){
        auto& window=found->second;window.graphics_target=true;window.paint_erase=false;
        if(window.background_raster){
            window.background_raster=false;rasters_.erase(dc_base+handle);raster_shared_.erase(dc_base+handle);
            native_gui_->graphics_surface(handle,{});
        }
    }
    return native_gui_->graphics_view(handle);
}
void WindowsServices::invalidate_window(std::uint64_t handle,bool erase) {
    auto& window = gui_.windows.at(handle); window.invalid = true;window.update_region.reset();
    // X64ARM_GUI_SHOW_ERASE=0：顯示與改變大小時不送 WM_ERASEBKGND（對照用）。
    static const bool show_erase=[]{const auto* value=std::getenv("X64ARM_GUI_SHOW_ERASE");return !value || std::string_view(value)!="0";}();
    if(erase && show_erase && !window.builtin && !window.graphics_target && window.layered_pixels.empty())window.paint_erase=true;
    if (window.visible && std::none_of(gui_.queue.begin(), gui_.queue.end(), [&](const auto& msg) { return msg.window == handle && msg.message == 15; }))
        { GuiMessage msg{handle,0,0,15};msg.queue_priority=2;enqueue_gui_message(std::move(msg)); }
}
void WindowsServices::update_window_region(std::uint64_t handle,GuiRegion region) {
    auto& window=gui_.windows.at(handle);window.invalid=!region.empty();window.update_region=std::move(region);
    if(!window.invalid)window.paint_erase=false;
    if(!window.invalid && !window.internal_paint)
        std::erase_if(gui_.queue,[&](const auto& msg){return msg.window==handle && msg.message==15;});
    else if(window.visible && std::none_of(gui_.queue.begin(),gui_.queue.end(),[&](const auto& msg){return msg.window==handle && msg.message==15;})){
        GuiMessage msg{handle,0,0,15};msg.queue_priority=2;enqueue_gui_message(std::move(msg));
    }
}
void WindowsServices::finish_gui_erase_callback(const CallbackFrame& frame,std::uint64_t result) {
    const auto found=gui_.windows.find(frame.gui_erase_window);if(found==gui_.windows.end())return;
    auto& dc=gui_.contexts[0x10000000+frame.gui_erase_window];dc.paint_clip=frame.gui_erase_clip;gui_refresh_dc_clip(dc);found->second.erasing=false;
    if(!result && found->second.invalid)found->second.paint_erase=true;
}
void WindowsServices::erase_window(std::uint64_t handle,bool destroy_menus) {
    std::erase_if(gui_.carets,[&](const auto& entry){return entry.second.window==handle;});
    std::erase_if(gui_.mouse_clicks,[&](const auto& entry){return entry.second.window==handle;});
    gui_.status_icons.erase_owner(handle);gui_.attention.erase(handle);
    if(native_gui_){(void)native_gui_->status_icons(gui_.status_icons.values());(void)native_gui_->attention(handle,false,false);}
    gui_.native_attention_windows.erase(handle);
    cancel_power_notifications(handle);
    erase_mdi_window(handle);
    gui_.window_themes.erase(handle);gui_.dialog_textures.erase(handle);for(auto& [theme,data]:gui_.themes){(void)theme;if(data.window==handle)data.window=0;}
    release_raw_input(0,handle);
    std::erase_if(gui_.hotkeys,[&](const auto& entry){return entry.window==handle || entry.target_window==handle;});
    std::vector<std::uint64_t> canceled_sends;
    for(const auto& [token,request]:gui_.sent_messages)if(request.message.window==handle && !request.active && !request.done)canceled_sends.push_back(token);
    for(const auto token:canceled_sends)cancel_gui_send(token,1400);
    std::vector<std::uint64_t> children;for(const auto& [h,w]:gui_.windows)if(h!=handle && (w.parent==handle || w.owner==handle))children.push_back(h);
    for(const auto child:children)erase_window(child);
    if (auto* thumbnails = dwm_thumbnails(processes_)) {
        thumbnails->iconic.erase(handle);
        std::erase_if(thumbnails->entries, [&](const auto& entry) {
            if (entry.second.source != handle && entry.second.destination != handle) return false;
            if (auto* presenter = dynamic_cast<DwmThumbnailPresenter*>(native_gui_.get())) presenter->hide_thumbnail(entry.first);
            return true;
        });
    }
    if(const auto w=gui_.windows.find(handle);w!=gui_.windows.end() && w->second.resource_icon)gui_.icons.erase(w->second.resource_icon);
    unpublish_gui_window(handle);
    rasters_.erase(dc_base+handle);
    opengl_.swap_intervals.erase(handle);opengl_.pixel_formats.erase(dc_base+handle);
    if (native_gui_) native_gui_->destroy(handle);
    if(destroy_menus){const auto window=gui_.windows.find(handle);if(window!=gui_.windows.end())destroy_gui_menu(window->second.menu);}
    if(const auto menu=gui_.system_menus.find(handle);menu!=gui_.system_menus.end())destroy_gui_menu(menu->second);
    if(const auto window=gui_.windows.find(handle);window!=gui_.windows.end())
        for(const auto& [key,property]:window->second.properties)if(property.owns_atom)release_gui_atom(key.second,property.atom_job);
    if(gui_.windows.contains(handle) && gui_.windows.at(handle).owned_font)(gui_.font_natives.erase(gui_.windows.at(handle).font),gui_.fonts.erase(gui_.windows.at(handle).font));
    gui_.input_associations.erase(handle);std::erase_if(gui_.input_borrows,[&](const auto& v){return v.first.first==handle;});
    std::erase_if(gui_.input_windows,[&](const auto& entry){return entry.second==handle;});
    std::erase_if(gui_.input_window_targets,[&](const auto& entry){return entry.second==handle;});
    std::erase_if(gui_.mouse_tracking,[&](const auto& entry){return entry.second.window==handle;});
    if(const auto found=gui_.windows.find(handle);found!=gui_.windows.end() && found->second.generated_small_icon){
        release_cursor_frames(found->second.generated_small_icon);
        gui_.icons.erase(found->second.generated_small_icon);
    }
    if(const auto w=gui_.windows.find(handle);w!=gui_.windows.end()){
        for(const auto& [pattern,buffer]:w->second.posted_directory_patterns)
            if(buffer)gui_.control_notification_buffers.push_back(buffer);
    }
    gui_.windows.erase(handle);std::erase(gui_.z_order,handle);
    std::vector<std::uint64_t> calendar_parents;
    for(auto& [other,window]:gui_.windows){
        if(window.last_active_popup==handle)window.last_active_popup=0;
        if(window.tab && window.tab->tooltips==handle)window.tab->tooltips=0;
        if(window.calendar){auto& date=*window.calendar;bool changed=false;
            if(date.edit_window==handle){date.edit_window=0;date.editing=date.edit_request=date.commit_request=date.cancel_request=false;++date.edit_generation;changed=true;}
            if(date.updown_window==handle){date.updown_window=0;changed=true;}
            if(date.month_window==handle){date.month_window=0;date.open=date.open_request=date.close_request=false;date.pressed=-1;changed=true;}
            if(changed && !window.destroying)calendar_parents.push_back(other);
        }
        if(window.tooltip){auto& tip=*window.tooltip;
            const auto removed=[&](const auto& tool){return tool.owner==handle || ((tool.flags&1U) && tool.id==handle);};
            if(std::any_of(tip.tools.begin(),tip.tools.end(),[&](const auto& tool){return removed(tool) && (tool.identity==tip.shown || tool.identity==tip.current);})){hide_gui_tooltip(other);tip.current=0;tip.tracking=false;}
            if(std::erase_if(tip.tools,removed))++tip.revision;
        }
    }
    gui_.common_dialogs.erase(handle);
    gui_.shell_browsers.erase(handle);
    gui_.shell_open_with.erase(handle);
    if(gui_.appbars.erase(handle))notify_appbars(1);
    gui_.drag_lists.erase(handle);remove_drag_insertion(handle);
    if(gui_.clipboard_owner==handle){gui_.clipboard_owner=0;
        std::erase_if(gui_.clipboard,[](const auto& entry){return !entry.second;});
        std::erase_if(gui_.clipboard_order,[&](auto format){return !gui_.clipboard.contains(format);});
        std::erase_if(gui_.clipboard_types,[&](const auto& entry){return !gui_.clipboard.contains(entry.first);});
    }
    gui_.clipboard_listeners.erase(handle);gui_.clipboard_viewers.erase(handle);for(auto& [id,station]:gui_.station_namespaces){(void)id;station.clipboard_listeners.erase(handle);station.clipboard_viewers.erase(handle);}
    if(const auto dc=gui_.contexts.find(dc_base+handle);dc!=gui_.contexts.end() && dc->second.acquisition_region)gui_.regions.erase(dc->second.acquisition_region);
    gui_.saved_contexts.erase(dc_base+handle);erase_gui_dc(dc_base+handle);gui_.dc_objects.erase(dc_base+handle);std::erase_if(gui_.scroll_info,[&](const auto& entry){return entry.first.first==handle;});gui_.system_menus.erase(handle);
    if(gui_.focus==handle)gui_.focus=0;if(gui_.active==handle){gui_.active=0;present_gui_cursor();}if(gui_.capture==handle)gui_.capture=0;
    // Shell hook：被銷毀的登錄視窗不再收件；工作列視窗立即通知其他登錄視窗（之後的比對不會重複）。
    gui_.shell_hook_windows.erase(handle);
    if(const auto tracked=gui_.shell_hook_tracked.find(handle);tracked!=gui_.shell_hook_tracked.end()){
        const auto desktop=tracked->second.desktop;gui_.shell_hook_tracked.erase(tracked);if(gui_.shell_hook_active==handle)gui_.shell_hook_active=0;notify_shell_hook(2,handle,desktop);}
    std::erase_if(gui_.timers,[&](const auto& entry){return entry.first.window==handle;});
    std::erase_if(gui_.queue, [&](const auto& msg) { return msg.window == handle; }); ++gui_.destroyed;
    for(const auto parent:calendar_parents)present_gui(parent);
}
void WindowsServices::notify_clipboard(const GuiClipboardNoticeResult* published){
    const auto update=published?*published:clipboard_notice(ClipboardNoticeAction::Publish,0,0,gui_.clipboard_native_sequence);
    gui_.clipboard_sequence=update.state.sequence;gui_.clipboard_seen_publication=update.state.publication;
    for(const auto hwnd:gui_.clipboard_listeners)if(gui_.windows.contains(hwnd))enqueue_gui_message({hwnd,0,0,0x31d});
    gui_.clipboard_dirty=false;
    if(update.state.viewer)gui_.clipboard_notifications[threads_.current].push_back({update.state.viewer,0,0,0x308});
}
void WindowsServices::dispatch_clipboard_notifications(GuestState& state,GuestMemory& memory){
    const auto found=gui_.clipboard_notifications.find(threads_.current);if(found==gui_.clipboard_notifications.end())return;
    if(local_plain_service_)throw LocalServiceRefused{};
    std::vector<GuestCallback> callbacks;
    for(const auto& message:found->second)callbacks.push_back({resolve("user32.dll","SendMessageW").value,{message.window,message.message,message.wparam,message.lparam}});
    gui_.clipboard_notifications.erase(found);
    if(!callbacks.empty())start_callbacks(state,memory,std::move(callbacks),Continuation::GuiClipboardNotification,last_error_);
}
void WindowsServices::refresh_clipboard(bool local){
    std::optional<std::uint64_t> native;
    if(native_gui_ && interactive_station())native=native_gui_->clipboard_sequence();
    const auto update=clipboard_notice(local?ClipboardNoticeAction::Mutation:ClipboardNoticeAction::Poll,0,0,native);
    gui_.clipboard_sequence=update.state.sequence;
    const bool held_here=update.state.open_process==process_id();
    gui_.clipboard_open_thread=held_here?update.state.open_thread:0;
    gui_.clipboard_open_window=held_here?update.state.open_window:0;
    gui_.clipboard_dirty=held_here && update.state.pending_publication;
    const bool changed=gui_.clipboard_seen_publication!=update.state.publication;
    gui_.clipboard_native_sequence=native;
    if(local){gui_.clipboard_dirty=true;return;}
    if(native_gui_ && interactive_station() && (changed || !gui_.clipboard_native_text))gui_.clipboard_native_text=native_gui_->clipboard_text();
    if(changed){
        gui_.clipboard_seen_publication=update.state.publication;
        if(update.state.writer_process!=process_id()){gui_.clipboard_stale=true;gui_.clipboard_owner=0;}
        for(const auto hwnd:gui_.clipboard_listeners)if(gui_.windows.contains(hwnd))enqueue_gui_message({hwnd,0,0,0x31d});
    }
    if(update.notify && update.state.viewer)gui_.clipboard_notifications[threads_.current].push_back({update.state.viewer,0,0,0x308});
}
void WindowsServices::pump_mouse_tracking(){
    if(gui_.mouse_tracking.empty())return;
    if(native_gui_)if(const auto point=native_gui_->cursor_position())gui_.pointer_position=*point;
    update_mouse_tracking(gui_.pointer_position,true);
}
void WindowsServices::update_mouse_tracking(const std::array<std::int32_t,2>& point,bool deliver_hover){
    if(gui_.mouse_tracking.empty())return;
    const auto hit=gui_mouse_hit(gui_,point[0],point[1],gui_.input_desktop);
    for(auto it=gui_.mouse_tracking.begin();it!=gui_.mouse_tracking.end();){auto& track=it->second;const bool nonclient=(track.flags&16)!=0;
        const auto found=gui_.windows.find(track.window);if(found==gui_.windows.end()){it=gui_.mouse_tracking.erase(it);continue;}
        const auto notify=[&](unsigned message,std::uint64_t wp,std::uint64_t lp){
            GuiMessage event{track.window,wp,lp,message};
            event.thread=it->first;event.queue_priority=1;
            event.modifiers=((gui_.async_keyboard[16]&128)?1U:0U)|((gui_.async_keyboard[17]&128)?2U:0U)|((gui_.async_keyboard[18]&128)?4U:0U);
            event.queued_cursor=point;
            enqueue_gui_message(std::move(event),false);
        };
        if(hit.first!=track.window || ((hit.second!=1)!=nonclient)){
            if(track.flags&2)notify(nonclient?0x2a2:0x2a3,0,0);it=gui_.mouse_tracking.erase(it);continue;
        }
        if(track.flags&1){const auto dx=static_cast<std::int64_t>(point[0])-track.anchor[0],dy=static_cast<std::int64_t>(point[1])-track.anchor[1];
            const auto half_x=std::max<std::int64_t>(1,gui_.mouse_hover_width/2),half_y=std::max<std::int64_t>(1,gui_.mouse_hover_height/2);
            if(dx< -half_x || dx>=half_x || dy< -half_y || dy>=half_y){track.anchor=point;track.deadline=runtime_.clock_ticks+std::uint64_t{track.hover_time}*10000;}
            if(deliver_hover && runtime_.clock_ticks>=track.deadline){const auto origin=nonclient?std::array<std::int64_t,2>{}:gui_client_origin(gui_,track.window);const auto position=static_cast<std::uint16_t>(point[0]-origin[0])|(std::uint64_t{static_cast<std::uint16_t>(point[1]-origin[1])}<<16);
                const auto keys=((gui_.async_keyboard[1]&128)?1U:0U)|((gui_.async_keyboard[2]&128)?2U:0U)|((gui_.async_keyboard[16]&128)?4U:0U)|((gui_.async_keyboard[17]&128)?8U:0U)|((gui_.async_keyboard[4]&128)?16U:0U)|((gui_.async_keyboard[5]&128)?32U:0U)|((gui_.async_keyboard[6]&128)?64U:0U);
                notify(nonclient?0x2a0:0x2a1,nonclient?hit.second:keys,position);track.flags&=~1U;}
        }
        if(!(track.flags&3))it=gui_.mouse_tracking.erase(it);else ++it;
    }
}
void WindowsServices::pump_gui(GuestMemory& memory, bool wait,std::uint64_t wait_ticks) {
    detail::peek_idle_invalidate(); // 抽取宿主事件可能產生訊息、回呼與滑鼠輸入
    GuiPumpTrace trace(process_id());
    GuiIcon system_cursor;
    if(const auto* found=gui_.cursor?resolve_gui_cursor(gui_.cursor,system_cursor):nullptr;found && !found->animation_sequence.empty()){
        const auto& icon=*found;const auto step=icon_animation_step(icon,runtime_.clock_ticks>=gui_.cursor_animation_start?runtime_.clock_ticks-gui_.cursor_animation_start:0);
        if(step!=gui_.cursor_animation_step && (!native_gui_ || !interactive_station() || native_gui_->set_cursor(&icon.animation_frames.at(icon.animation_sequence[step]),gui_.cursor_count>=0)))gui_.cursor_animation_step=step;
    }
    trace.next("appbars");poll_appbars();
    // MCI 播放（影片依時間繪製、MM_MCINOTIFY 完成通知）與待派送的 wave／影片回呼原本只在完整排程輪詢；以 PeekMessage 迴圈等
    // 開場影片結束的程式（三國志 VII）一直停在訊息幫浦裡，完整排程不會發生。這裡依同一間隔推進（X64ARM_RESIDENT_MEDIA_POLL_MS，預設 10，0 關閉）。
    {
        static const std::uint64_t media_poll_ticks=[] {const auto* value=std::getenv("X64ARM_RESIDENT_MEDIA_POLL_MS");
            return (value && *value?std::strtoull(value,nullptr,10):UINT64_C(10))*10000U;}();
        static std::uint64_t last_media_poll=0;
        if(media_poll_ticks && (mci_waiting() || directshow_active() || !wave_callbacks_.empty())){
            const auto now=detail::monotonic_ticks();
            // 影片時鐘與 MCI 完成判定依客體時鐘；PeekMessage 的常駐路徑不一定經過時鐘同步，先與 API 入口相同地同步一次。
            if(now-last_media_poll>=media_poll_ticks){last_media_poll=now;trace.next("media");retired(memory,0);poll_wave_output(memory);}
        }
    }
    trace.next("power");poll_power_notifications(memory);
    trace.next("dinput");poll_dinput();
    trace.next("joystick_capture");poll_joystick_captures();
    trace.next("shell");poll_shell_notifications(memory);
    trace.next("desktop");poll_desktop_notifications();
    trace.next("shell_hooks");poll_shell_hooks();
    trace.next("cursor_clip");
    if(gui_.cursor_clip){auto point=gui_.pointer_position;if(native_gui_)if(const auto current=native_gui_->cursor_position())point=*current;const auto& rect=*gui_.cursor_clip;
        const auto constrained=gui_clip_cursor_point(point,rect);
        if(native_gui_ && point!=constrained)native_gui_->set_cursor_position(constrained[0],constrained[1]);gui_.pointer_position=constrained;}
    trace.next("clipboard");
    // 明確的 Clipboard API 仍立即同步；事件輪詢僅為已登錄的監聽視窗查詢宿主。
    if((!gui_.clipboard_listeners.empty() || !gui_.clipboard_viewers.empty()) && runtime_.clock_ticks>=gui_.clipboard_poll_deadline){
        // 監聽視窗的更新通知只排入訊息佇列，協調者本地即可完成；剪貼簿檢視鏈要同步送出訊息，在取出任何訊息前交回完整路徑。
        if(local_plain_service_ && !gui_.clipboard_viewers.empty())throw LocalServiceRefused{};
        gui_.clipboard_poll_deadline=runtime_.clock_ticks+160000;refresh_clipboard();
        if(local_plain_service_ && !gui_.clipboard_notifications.empty())throw LocalServiceRefused{};
    }
    trace.next("remote_frames");poll_remote_frames();
    trace.next("window_events");poll_window_events();
    if (auto* thumbnails = dwm_thumbnails(processes_); thumbnails && (!thumbnails->entries.empty() || !thumbnails->iconic.empty())) {
#include "windows_dwm_thumbnail_render.inc"
        dwm_refresh(*thumbnails, false);
    }
    trace.next("carets");pump_gui_carets(memory);
    trace.next("raster_flush");for(auto& [key,surface]:rasters_){(void)key;surface->flush();}
    trace.next("socket_lookup");poll_socket_lookups(memory);
    trace.next("network");pump_gui_network();
    trace.next("builtin_paint");
    // 自繪控制項先收到 WM_PAINT；stock procedure 同步回呼父視窗並回收 scratch。
    for(const auto& [handle,w]:gui_.windows)if(w.builtin && ((gui_control_class(w)==u"button" && (w.style&15)==11) || (gui_control_class(w)==u"static" && (w.style&31)==13) || (gui_control_class(w)==u"systabcontrol32" && (w.style&0x2000U))) && w.invalid && w.redraw && w.visible && gui_.windows.contains(w.parent) && gui_.windows.at(w.parent).visible){
        if(std::none_of(gui_.queue.begin(),gui_.queue.end(),[&](const auto& msg){return msg.window==handle && msg.message==15;})){GuiMessage msg{handle,0,0,15};msg.queue_priority=2;enqueue_gui_message(std::move(msg));}
    }
    trace.next("timers");
    for(auto& [key,timer]:gui_.timers)if(timer.deadline<=runtime_.clock_ticks){
        const auto pending=[&](const auto& m){return m.window==key.window && m.message==key.message && m.wparam==key.id && m.thread==timer.thread;};
        if(std::none_of(gui_.queue.begin(),gui_.queue.end(),pending)){
            GuiMessage msg{key.window,key.id,timer.procedure,key.message};
            msg.thread=timer.thread;msg.queue_priority=3;enqueue_gui_message(std::move(msg));
        }
        timer.deadline=gui_.timer_deadline(runtime_.clock_ticks+timer.interval,timer.coalescing_tolerance,key);
    }
    for(auto& [handle,w]:gui_.windows)if(w.header && w.header->filter_editing && w.header->filter_deadline && w.header->filter_deadline<=runtime_.clock_ticks){auto& control=*w.header;
        if(std::none_of(gui_.queue.begin(),gui_.queue.end(),[&](const auto& msg){return msg.window==handle && msg.message==0x10019 && msg.wparam==control.filter_item && msg.lparam==control.filter_generation;})){GuiMessage msg{handle,control.filter_item,control.filter_generation,0x10019};msg.thread=w.thread;msg.queue_priority=3;enqueue_gui_message(std::move(msg));}}
    trace.next("mouse_tracking");pump_mouse_tracking();
    trace.next("native_deadline");
    if (!native_gui_ || (!wait && wait_ticks==gui_native_poll_deferred)) return;
    // 宿主事件等待不得越過客體訊息計時器與排程 deadline；100 ns 為 Windows clock tick。
    auto bounded=wait?std::min(wait_ticks,UINT64_C(500000)):0;
    const auto caret_deadline=gui_caret_deadline();bounded=std::min(bounded,caret_deadline>runtime_.clock_ticks?caret_deadline-runtime_.clock_ticks:0);
    for(const auto& [key,timer]:gui_.timers){(void)key;bounded=std::min(bounded,timer.deadline>runtime_.clock_ticks?timer.deadline-runtime_.clock_ticks:0);}
    for(const auto& [handle,w]:gui_.windows){(void)handle;if(w.header && w.header->filter_editing && w.header->filter_deadline)bounded=std::min(bounded,w.header->filter_deadline>runtime_.clock_ticks?w.header->filter_deadline-runtime_.clock_ticks:0);}
    bounded=std::min(bounded,gui_.attention.deadline()>runtime_.clock_ticks?gui_.attention.deadline()-runtime_.clock_ticks:0);
    for(const auto& capture:gui_.joystick_captures)if(capture)bounded=std::min(bounded,capture->deadline>runtime_.clock_ticks?capture->deadline-runtime_.clock_ticks:0);
    trace.next(bounded?"native_wait":"native_poll"); // 有等待時間的呼叫含阻塞時間，分開統計
    const auto before=std::chrono::steady_clock::now();auto events=native_gui_->poll_for(bounded*100);
    trace.next("retired");
    if(wait){const auto elapsed=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-before).count();if(elapsed>0){if(!runtime_.host_clock)runtime_.clock_ticks+=static_cast<std::uint64_t>(elapsed)/100;retired(memory,0);}}
    trace.next("event_translation");
    for (auto msg : events) {
        if(msg.message==0x10041){queue_webbrowser_event(msg);continue;}
        if(msg.message==0x10043 || msg.message==0x10045 || msg.message==0x10046){queue_web_page_event(memory,msg);continue;}
        if(msg.message==0x1000d && !msg.wparam){
            // 宿主應用失去前景沒有新的客體 HWND。先撤銷擷取與移動迴圈的世代，
            // 再由原 owner 的執行緒派送 WM_CAPTURECHANGED，保留可重入通知契約。
            const auto previous=gui_.capture;
            if(previous){
                gui_.capture=0;++gui_.capture_generation;
                const auto owner=gui_.windows.find(previous);
                if(owner!=gui_.windows.end()){
                    if(gui_.sent_messages.size()>=8192)throw HostCallFault("滑鼠擷取通知佇列超過上限");
                    GuiSentMessage request;request.message={previous,0,0,0x215};
                    request.receiver=owner->second.thread;request.wide=owner->second.unicode;
                    gui_.sent_messages.emplace(gui_.next_object++,std::move(request));
                }
            }
            continue;
        }
        if(msg.status_icon){if(const auto translated=gui_.status_icons.event(*msg.status_icon);translated && gui_.windows.contains(translated->owner))enqueue_gui_message({translated->owner,translated->wparam,translated->lparam,translated->message});continue;}
        msg.queue_priority=msg.message==15?2:1;
        // BlockInput：封鎖期間丟棄宿主的鍵盤與滑鼠事件（注入的事件照常）；封鎖者已結束時解除。
        if(const auto blocker=gui_input_blocker().load();blocker && !msg.injected && ((msg.message>=0x100 && msg.message<=0x108) || (msg.message>=0x200 && msg.message<=0x20e))){
            if(threads_.items.contains(blocker))continue;
            gui_input_blocker().store(0);
        }
        if(msg.message==0x20a || msg.message==0x20e)dinput_mouse_wheel(static_cast<std::int16_t>(msg.wparam>>16),msg.message==0x20e);
        const bool physical_key=msg.message>=0x100 && msg.message<=0x105;
        const bool physical_mouse=msg.message>=0x200 && msg.message<=0x20e;
        if(physical_key || physical_mouse || msg.message==0x10004){
            gui_.last_input_ticks=runtime_.clock_ticks;
            const auto key=[&](unsigned code,bool down){auto& value=gui_.async_keyboard[code];if(down && !(value&0x80))value|=1;value=static_cast<std::uint8_t>((value&1U)|(down?0x80U:0));};
            if(!physical_key){key(16,(msg.modifiers&1) || gui_.injected_keys[16]==1);key(17,(msg.modifiers&2) || gui_.injected_keys[17]==1);key(18,(msg.modifiers&4) || gui_.injected_keys[18]==1);}
            if(msg.message==0x100 || msg.message==0x101 || msg.message==0x104 || msg.message==0x105){
                observe_gui_key(msg,msg.injected);
                // 原生視窗注入沿用 SendInput 的 DirectInput 後台；保留按住／放開狀態，
                // 不讓實體鍵盤快照抹掉尚未收到實體事件的注入輸入。
                if(msg.injected && msg.wparam!=0xe7 && msg.wparam<256){
                    auto scan=static_cast<unsigned>((msg.lparam>>16)&255U);
                    if(msg.lparam&0x1000000U)scan|=0xe000U;
                    if(!scan || msg.wparam==19)scan=windows_physical_scan(static_cast<unsigned>(msg.wparam));
                    if(scan)inject_dinput(true,(scan&0xff00U)==0xe100U?0xc5U:(scan&255U)|((scan&0xff00U)?0x80U:0),
                        msg.message==0x100 || msg.message==0x104?1:0,static_cast<std::uint32_t>(runtime_.clock_ticks/10000));
                }
            }
            // 原生視窗注入的滑鼠按鍵同樣送進 DirectInput 後台（與 SendInput 相同）：只以 DirectInput 讀滑鼠按鈕的程式才收得到自動化點擊。
            if(msg.injected && physical_mouse){
                const auto button=msg.message==0x201 || msg.message==0x202?3U:msg.message==0x204 || msg.message==0x205?4U:msg.message==0x207 || msg.message==0x208?5U:0U;
                if(button)inject_dinput(false,button,msg.message==0x201 || msg.message==0x204 || msg.message==0x207?1:0,static_cast<std::uint32_t>(runtime_.clock_ticks/10000));
            }
            if(physical_mouse || msg.message==0x10004){key(1,msg.wparam&1);key(2,msg.wparam&2);key(4,msg.wparam&16);key(5,msg.wparam&32);key(6,msg.wparam&64);}
        }
        // 實體按鍵的 Raw Input 來自宿主鍵盤狀態輪詢；注入（自動化）按鍵沒有實體狀態，比照 SendInput 在此產生。
        struct RawInjecting {bool& flag;bool previous;~RawInjecting(){flag=previous;}} raw_injecting{raw_input_injecting_,std::exchange(raw_input_injecting_,msg.injected)};
        if(physical_key && msg.injected && raw_input_)
            raw_input_keyboard(msg,static_cast<std::uint32_t>(runtime_.clock_ticks/10000),0,automation_raw_device(*raw_input_,true));
        // 注入的滾輪同樣產生 Raw Input（RI_MOUSE_WHEEL／RI_MOUSE_HWHEEL，usButtonData 為滾動量）。
        if((msg.message==0x20a || msg.message==0x20e) && msg.injected && raw_input_)
            raw_input_mouse(0,0,0,msg.message==0x20a?0x400U:0x800U,static_cast<std::uint16_t>(msg.wparam>>16),
                            static_cast<std::uint32_t>(runtime_.clock_ticks/10000),0,automation_raw_device(*raw_input_,false));
        // 注入的滑鼠移動：以 Raw Input 相對位移送出（依 Raw Input 自繪游標的程式只看相對位移）。
        // 起點取視窗中央（游標置中的程式常見初始位置），之後以上一次注入位置為基準。
        if(msg.message==0x200 && msg.injected){
            const auto x=static_cast<std::int32_t>(static_cast<std::int16_t>(msg.lparam&0xffffU)),y=static_cast<std::int32_t>(static_cast<std::int16_t>((msg.lparam>>16)&0xffffU));
            if(!automation_mouse_){const auto found=gui_.windows.find(msg.window);
                automation_mouse_=found!=gui_.windows.end()?std::pair{static_cast<std::int32_t>(found->second.width/2),static_cast<std::int32_t>(found->second.height/2)}:std::pair{x,y};}
            if(raw_input_)
                raw_input_mouse(0,x-automation_mouse_->first,y-automation_mouse_->second,0,0,
                                static_cast<std::uint32_t>(runtime_.clock_ticks/10000),0,automation_raw_device(*raw_input_,false));
            // 與 SendInput 相同，相對位移也送進 DirectInput 滑鼠軸（只以 DirectInput 讀滑鼠的程式才看得到自動化轉向）。
            {const auto time=static_cast<std::uint32_t>(runtime_.clock_ticks/10000);
             if(const auto dx=x-automation_mouse_->first)inject_dinput(false,0,dx,time);
             if(const auto dy=y-automation_mouse_->second)inject_dinput(false,1,dy,time);}
            automation_mouse_=std::pair{x,y};
        }
        // 注入的滑鼠按鍵：RI_MOUSE_{LEFT,RIGHT,MIDDLE}_BUTTON_{DOWN,UP}。
        if(msg.message>=0x201 && msg.message<=0x209 && msg.injected && raw_input_){
            static constexpr std::uint16_t flags[]={0x1,0x2,0x1,0x4,0x8,0x4,0x10,0x20,0x10}; // DOWN、UP、DBLCLK（視同 DOWN）
            raw_input_mouse(0,0,0,flags[msg.message-0x201],0,
                            static_cast<std::uint32_t>(runtime_.clock_ticks/10000),0,automation_raw_device(*raw_input_,false));
        }
        // 非同步按鍵狀態與 Raw Input 已依實體按鍵處理；之後的同步狀態與客體訊息改用 SwapMouseButton 的邏輯按鍵。
        swap_gui_mouse_buttons(memory,msg);
        if((msg.message==0x100 || msg.message==0x101 || msg.message==0x104 || msg.message==0x105) && match_gui_hotkey(msg))continue;
        if((physical_key && !raw_legacy_enabled(true)) || (physical_mouse && !raw_legacy_enabled(false)))continue;
        if(msg.message==0x10004){ // 原生 tracking loop 消耗的放開事件只同步狀態，不重送客體輸入。
            const auto target=gui_.windows.find(msg.window);
            const auto owner=target==gui_.windows.end()?0:target->second.thread;
            auto& keyboard=threads_.input_queue(owner?owner:threads_.current).keys;
            keyboard[1]=(msg.wparam&1)?0x80:0;keyboard[2]=(msg.wparam&2)?0x80:0;keyboard[4]=(msg.wparam&16)?0x80:0;
            keyboard[16]=(msg.modifiers&1)?0x80:0;keyboard[17]=(msg.modifiers&2)?0x80:0;keyboard[18]=(msg.modifiers&4)?0x80:0;
            continue;
        }
        const auto found = gui_.windows.find(msg.window); if (found == gui_.windows.end()) continue;
        auto& w=found->second;if(w.desktop_object!=gui_.input_desktop)continue;
        if(msg.message>=0xa0 && msg.message<=0xad){
            if(msg.message==0xa0 && !gui_.mouse_tracking.empty()){
                const auto point=msg.has_point && msg.screen_point?msg.point:
                    std::array<std::int32_t,2>{static_cast<std::int16_t>(msg.lparam),static_cast<std::int16_t>(msg.lparam>>16)};
                update_mouse_tracking(point,false);
            }
            if(!msg.injected)msg.queued_time=static_cast<std::uint32_t>(runtime_.clock_ticks/10000);
            classify_gui_click(memory,msg,static_cast<std::int32_t>(msg.wparam));
        }
        if(msg.message==0x10009 || msg.message==0x10006){
            if(!msg.injected)msg.queued_time=static_cast<std::uint32_t>(runtime_.clock_ticks/10000);
            classify_gui_click(memory,msg,1,true);
        }
        if(msg.message==0x1000d){
            if(msg.wparam && !(w.ex_style&0x08000000U)){
                if(gui_.active!=msg.window)queue_gui_mouse(msg,true);
                // 從其他程序的視窗切回時，本程序的作用中視窗沒有改變，不重送啟用訊息，但仍要回到疊放順序上方。
                else if(foreign_window_above(msg.window))raise_gui_window(msg.window);
            }
            continue;
        }
        const bool input=msg.message==0x10 || msg.message==0x10010 || msg.message==0x10011 || msg.message==0x10013 || msg.message==0x10014 || (msg.message>=0x100 && msg.message<=0x10f) || (msg.message>=0x200 && msg.message<=0x20e) || (msg.message>=0x300 && msg.message<=0x304) || (msg.message>=0x10001 && msg.message<=0x1000b);
        if((input || msg.message==0x10013) && !gui_window_input_enabled(gui_,msg.window))continue;
        if(msg.message==0x10013){
            if(gui_.focus!=msg.window){const auto previous=gui_.focus;gui_.focus=msg.window;
                const auto send_focus=[&](std::uint64_t handle,std::uint32_t code,std::uint64_t other){const auto target=gui_.windows.find(handle);if(target==gui_.windows.end())return;
                    if(gui_.sent_messages.size()>=8192)throw HostCallFault("焦點訊息佇列超過上限");GuiSentMessage request;request.message={handle,other,0,code};request.receiver=target->second.thread;request.wide=target->second.unicode;gui_.sent_messages.emplace(gui_.next_object++,std::move(request));};
                if(previous)send_focus(previous,8,msg.window);send_focus(msg.window,7,previous);
            }continue;
        }
        if(msg.message==0x10014){if(gui_control_class(w)==u"edit"){
            const auto length=static_cast<std::uint32_t>(w.title.size());w.edit_start=std::min(static_cast<std::uint32_t>(msg.wparam),length);w.edit_end=std::min(static_cast<std::uint32_t>(msg.lparam),length);
        }continue;}
        if(imm_native_message(msg))continue;
        if(gui_native_control_message(memory,msg))continue;
        if(physical_mouse){queue_gui_mouse(std::move(msg));continue;}
        if(physical_key){
            if(gui_.focus && gui_.windows.contains(gui_.focus))msg.window=gui_.focus;
            else if(gui_.active && gui_.windows.contains(gui_.active)){msg.window=gui_.active;if(msg.message==0x100)msg.message=0x104;else if(msg.message==0x101)msg.message=0x105;}
            if(!gui_window_input_enabled(gui_,msg.window))continue;
        }

        if(msg.message==0x10011 && gui_control_class(w)==u"toolbarwindow32"){
            if(msg.wparam>=w.toolbar_buttons.size())continue;
            const auto index=static_cast<std::size_t>(msg.wparam);auto& button=w.toolbar_buttons[index];
            if(static_cast<std::uint64_t>(button.command)!=msg.lparam || !(button.state&4U) || (button.state&8U) || (button.style&1U))continue;
            if(button.style&2U){
                if(button.style&4U){
                    auto first=index,last=index+1;while(first && (w.toolbar_buttons[first-1].style&4U) && !(w.toolbar_buttons[first-1].style&1U))--first;
                    while(last<w.toolbar_buttons.size() && (w.toolbar_buttons[last].style&4U) && !(w.toolbar_buttons[last].style&1U))++last;
                    for(auto i=first;i<last;++i)w.toolbar_buttons[i].state=static_cast<std::uint8_t>((w.toolbar_buttons[i].state&~1U)|(i==index?1U:0U));
                }else button.state^=1U;
            }
            const auto parent=w.parent,toolbar=msg.window;const auto command=static_cast<std::uint32_t>(button.command)&65535U;
            if(native_gui_)present_native_window(toolbar,w);enqueue_gui_message({parent,command,toolbar,0x111});continue;
        }
        if(msg.message==0x10003 && gui_control_class(w)==u"button"){
            // 內部對話框控制項沒有客體 WNDPROC；原生 action 已完成按下／放開，
            // 直接送共用的 BN_CLICKED。客體控制項仍走 BM_CLICK 以保留 subclass。
            if(w.builtin && !w.procedure){if(const auto notify=complete_gui_button_click(msg.window))enqueue_gui_message(*notify);}
            else {msg.message=0xf5;enqueue_gui_message(msg);}
            continue;
        }
        if(msg.message>=0x10001 && msg.message<=0x10003){
            const auto handle=msg.window;unsigned notification=0;
            if(msg.message==0x10001){
                // SHLimitInputEdit：原生 Edit 的鍵入與輸入法確定文字不經 WM_CHAR，套用前先移除這次新插入片段中不允許的字元（既有文字不動），
                // 再把第一個被擋下的字元投遞為 WM_CHAR，由子類別程序發出提示音與氣球提示（它判定不允許時不轉送，字元不會插入）。
                char16_t rejected=0;
                if(gui_control_class(w)==u"edit")if(const auto limit=shell_limit_inputs_.find(handle);limit!=shell_limit_inputs_.end()){
                    const auto& rule=limit->second;const auto& old_text=w.title;
                    std::size_t prefix=0;while(prefix<old_text.size() && prefix<msg.text.size() && old_text[prefix]==msg.text[prefix])++prefix;
                    std::size_t suffix=0;
                    while(suffix<old_text.size()-prefix && suffix<msg.text.size()-prefix && old_text[old_text.size()-1-suffix]==msg.text[msg.text.size()-1-suffix])++suffix;
                    const auto end=msg.text.size()-suffix;std::u16string kept=msg.text.substr(0,prefix);std::vector<std::size_t> removed;
                    for(auto i=prefix;i<end;++i){
                        const auto c=msg.text[i];
                        const bool ok=c<0x20 || ((rule.invalid.empty() || rule.invalid.find(c)==std::u16string::npos) && (rule.valid.empty() || rule.valid.find(c)!=std::u16string::npos));
                        if(ok)kept+=c;else{if(!rejected)rejected=c;removed.push_back(i);}
                    }
                    if(rejected){
                        kept+=msg.text.substr(end);
                        // 選取位置往前移動「位於它之前而被移除的字元數」。
                        for(auto& index:msg.indices)index-=static_cast<std::uint32_t>(std::lower_bound(removed.begin(),removed.end(),static_cast<std::size_t>(index))-removed.begin());
                        msg.text=std::move(kept);
                    }
                }
                const auto previous=w.title;w.title=msg.text.substr(0,w.text_limit);notification=gui_control_class(w)==u"combobox"?5:0x300;
                if(gui_control_class(w)==u"edit"){const auto length=static_cast<std::uint32_t>(w.title.size());
                    w.edit_start=msg.indices.size()==2?std::min(msg.indices[0],length):length;w.edit_end=msg.indices.size()==2?std::min(msg.indices[1],length):length;
                    if(w.title!=previous){w.edit_undo=previous;w.edit_modified=true;enqueue_gui_message({w.parent,UINT64_C(0x4000000)|(w.id&65535U),handle,0x111});}}
                if(rejected){if(native_gui_)present_native_window(handle,w);enqueue_gui_message({handle,rejected,1,0x102});} // 原生欄位改回過濾後的文字
            }
            else if(msg.message==0x10002){
                if(gui_control_class(w)==u"systreeview32"){
                    if(msg.wparam>=w.items.size())continue;
                    const auto action=msg.lparam==2?2U:1U;
                    msg.lparam=w.items[static_cast<std::size_t>(msg.wparam)].handle;msg.wparam=action;msg.message=0x10010;
                    // 共用同步通知完成後才投影結果；先回畫舊項目會讓每次選取跳動。
                    enqueue_gui_message(std::move(msg));continue;
                }
                const auto previous=w.selection;w.selection=static_cast<std::int32_t>(msg.wparam);
                const bool multiple=gui_control_class(w)==u"listbox" && (w.style&(0x8U|0x800U));
                if(multiple){
                    for(auto& item:w.items)item.state&=~1U;
                    for(const auto index:msg.indices)if(index<w.items.size())w.items[index].state|=1U;
                    if(w.selection<0 || static_cast<std::size_t>(w.selection)>=w.items.size())w.selection=previous;
                } else if(w.selection<0 || static_cast<std::size_t>(w.selection)>=w.items.size())continue;
                if(gui_control_class(w)==u"combobox")w.title=w.items[static_cast<std::size_t>(w.selection)].text;notification=1;
            }
            present_gui(handle);enqueue_gui_message({w.parent,(static_cast<std::uint64_t>(notification)<<16)|(w.id&65535),handle,0x111});continue;
        }
        if(msg.message==0x1000c){
            const auto next=msg.wparam==1?2U:msg.wparam==2?3U:1U;
            const auto old_state=w.show_command;const auto old_width=w.width,old_height=w.height;const auto old_x=w.x,old_y=w.y;
            if(old_state==1 && next!=1)w.normal_rect=std::array<std::int32_t,4>{w.x,w.y,static_cast<std::int32_t>(w.width),static_cast<std::int32_t>(w.height)};
            if(next==2)w.restore_maximized=old_state==3;
            w.show_command=next;w.style=(w.style&~0x21000000U)|(next==2?0x20000000U:next==3?0x01000000U:0U);
            if(next!=2){w.width=static_cast<std::uint32_t>(msg.lparam&65535);w.height=static_cast<std::uint32_t>((msg.lparam>>16)&65535);if(msg.has_point){w.x=msg.point[0];w.y=msg.point[1];}if(next==1)w.normal_rect=std::array<std::int32_t,4>{w.x,w.y,static_cast<std::int32_t>(w.width),static_cast<std::int32_t>(w.height)};}
            if(gui_geometry_trace_enabled()){const auto f=gui_frame_insets(w);
                std::fprintf(stderr,"[gui-geometry] pid=%u hwnd=%llx op=native state=%u old=%d,%d %ux%u model=%d,%d %ux%u frame=%u,%u,%u,%u\n",
                    process_id(),static_cast<unsigned long long>(msg.window),next,old_x,old_y,old_width,old_height,w.x,w.y,w.width,w.height,f.left,f.top,f.right,f.bottom);}
            if(old_state!=next && w.procedure){
                // 使用者從 Dock、標題列按鈕或系統最小化、還原、最大化：在視窗執行緒依 ShowWindow 的順序通知。
                std::vector<GuestCallback> calls;append_window_state(calls,msg.window,old_state,0x8034U);
                for(auto& call:calls){
                    if(gui_.sent_messages.size()>=8192)throw HostCallFault("視窗狀態通知佇列超過上限");
                    GuiSentMessage request;request.rpc=std::move(call);request.receiver=w.thread;gui_.sent_messages.emplace(gui_.next_object++,std::move(request));
                }
                if(next!=2)invalidate_window(msg.window,true);continue;
            }
            if(old_x!=w.x || old_y!=w.y)enqueue_gui_message({msg.window,0,gui_move_lparam(w),3});
            if(old_state!=next || old_width!=w.width || old_height!=w.height)enqueue_gui_message({msg.window,msg.wparam,next==2?0:msg.lparam,5});
            if(next!=2)invalidate_window(msg.window,old_state!=next || old_width!=w.width || old_height!=w.height);continue;
        }
        if (msg.message == 5 && msg.wparam!=1) {
            if(gui_geometry_trace_enabled())std::fprintf(stderr,"[gui-geometry] pid=%u hwnd=%llx op=native-size old=%ux%u size=%llux%llu\n",process_id(),
                static_cast<unsigned long long>(msg.window),found->second.width,found->second.height,static_cast<unsigned long long>(msg.lparam&65535),static_cast<unsigned long long>((msg.lparam>>16)&65535));
            const auto resized=found->second.width!=(msg.lparam&65535) || found->second.height!=((msg.lparam>>16)&65535);
            found->second.width = static_cast<std::uint32_t>(msg.lparam & 65535); found->second.height = static_cast<std::uint32_t>((msg.lparam >> 16) & 65535);
            invalidate_window(msg.window,resized);
        }
        if (gui_.queue.size() >= 10000) throw HostCallFault("GUI 訊息佇列超過上限");
        enqueue_gui_message(msg);
    }
    trace.next("mouse_tracking_after");pump_mouse_tracking();
}
void WindowsServices::append_window_event(std::vector<GuestCallback>& callbacks,std::uint64_t window,WindowObjectEvent kind){
    const auto event=static_cast<std::uint32_t>(kind);
    if(std::any_of(gui_.event_hooks.begin(),gui_.event_hooks.end(),[&](const auto& item){
        return item.second.minimum<=event && event<=item.second.maximum && (!item.second.process || item.second.process==process_id());
    }))callbacks.push_back({resolve("user32.dll","NotifyWinEvent").value,{event,window,0,0}});
}
void WindowsServices::append_window_state(std::vector<GuestCallback>& callbacks,std::uint64_t handle,std::uint32_t previous,std::uint32_t flags){
    const auto& window=gui_.windows.at(handle);
    // WM_MOVE／WM_SIZE 由 DefWindowProc 依 WM_WINDOWPOSCHANGED 產生。SDL 只在 WM_WINDOWPOSCHANGED 記錄最小化、還原與顯示狀態。
    if(window.procedure)callbacks.push_back({resolve("internal-window-interaction","StateChanged").value,{handle,flags}});
    if(flags&0xc0U)append_window_event(callbacks,handle,(flags&0x40U)?WindowObjectEvent::Show:WindowObjectEvent::Hide);
    if(window.show_command!=previous)append_window_event(callbacks,handle,WindowObjectEvent::Location);
}
void WindowsServices::destroy_window(GuestState& state, GuestMemory& memory, std::uint64_t handle, bool default_proc) {
    auto& window = gui_.windows.at(handle);
    if (window.destroying) { complete_call(state,memory,0); return; }
    window.destroying = true;
    std::vector<GuestCallback> callbacks;
    // 銷毀作用中的 MDI 子視窗前先交棒；沒有其他可用子視窗時通知它停用（啟用對象為空），應用程式藉此還原框架選單。
    if(window.mdi_child)if(const auto parent=gui_.windows.find(window.parent);parent!=gui_.windows.end() && parent->second.mdi && !parent->second.destroying && parent->second.mdi->active==handle) {
        const auto next=next_mdi_child(window.parent,handle,false);
        callbacks=activate_mdi(window.parent,next==handle?0:next,memory);
    }
    if(gui_.clipboard_owner==handle && !gui_.clipboard_ole_object && std::any_of(gui_.clipboard.begin(),gui_.clipboard.end(),[](const auto& entry){return !entry.second;}))
        callbacks.push_back({resolve("user32.dll","SendMessageW").value,{handle,0x306,0,0}});
    append_window_event(callbacks,handle,WindowObjectEvent::Destroy);
    callbacks.push_back({resolve("internal-window","NotifyDestruction").value,{handle}});
    start_callbacks(state, memory, std::move(callbacks), default_proc ? Continuation::GuiDestroyDefault : Continuation::GuiDestroy, handle);
}
std::optional<std::uint32_t> WindowsServices::resume_gui(GuestState& state, GuestMemory& memory, const CallbackFrame& frame, std::uint64_t value) {
    const auto handle = frame.value;
    if (!gui_.windows.contains(handle)) { complete_call(state,memory,0); return std::nullopt; }
    const auto erase_with_releases=[&](std::uint64_t result){
        auto callbacks=revoke_gui_drop_targets(memory,handle);
        erase_window(handle);
        if(accessible_)callbacks.push_back({resolve("internal-accessible","AccProps.Reap").value,{}});
        start_callbacks(state,memory,std::move(callbacks),Continuation::Return,result);
        return std::optional<std::uint32_t>{};
    };
    if(frame.continuation==Continuation::GuiModalEnd)return erase_with_releases(gui_.windows.at(handle).dialog_result);
    if(frame.continuation==Continuation::GuiModalInit || frame.continuation==Continuation::GuiModalDispatch){
        if(frame.continuation==Continuation::GuiModalInit){auto& w=gui_.windows.at(handle);
            // 模態視窗的擁有者一律是頂層視窗（子視窗改用頂層祖先），停用整個框架；建立時已正規化的內建對話框不受影響。
            if(const auto root=w.owner?gui_root_window(w.owner):0;root)w.owner=root;
            w.visible=true;if(native_gui_)show_native_window(handle,true);if(gui_.windows.contains(w.owner)){
            w.modal_owner_was_enabled=gui_.shell_open_with.contains(handle)?gui_.shell_open_with.at(handle).owner_enabled:gui_.print_dialogs.contains(handle)?gui_.print_dialogs.at(handle).owner_enabled:gui_.common_dialogs.contains(handle)?gui_.common_dialogs.at(handle).owner_enabled:gui_.windows.at(w.owner).enabled;
            gui_set_window_enabled(gui_.windows.at(w.owner),false);present_gui(w.owner);}}
        return advance_gui_modal(state,memory,handle);
    }
    if(frame.continuation==Continuation::GuiModalSystemFilter || frame.continuation==Continuation::GuiModalFilter) {
        const auto buffer=gui_.windows.at(handle).modal_message_buffer;
        if(frame.continuation==Continuation::GuiModalSystemFilter && !value &&
           start_gui_hooks(state,memory,-1,0,0,buffer,Continuation::GuiModalFilter,handle))return std::nullopt;
        if(!value) {
            auto message=gui_.windows.at(handle).modal_message;
            const auto edited=gui_read_message(memory,buffer);message.window=edited.window;message.message=edited.message;
            message.wparam=edited.wparam;message.lparam=edited.lparam;
            if(dispatch_gui_modal_message(state,memory,handle,message))return std::nullopt;
        }
        return advance_gui_modal(state,memory,handle);
    }
    if (frame.continuation == Continuation::GuiNcCreate && value) {
        const auto& window = gui_.windows.at(handle);
        start_callbacks(state, memory, {{window.procedure, {handle, 1, 0, window.create_data}}}, Continuation::GuiCreate, handle); return std::nullopt;
    }
    std::uint64_t result = handle;
    if (frame.continuation == Continuation::GuiDestroy || frame.continuation == Continuation::GuiDestroyDefault) {
        return erase_with_releases(frame.continuation==Continuation::GuiDestroy?1:0);
    } else if ((frame.continuation == Continuation::GuiNcCreate && !value) || (frame.continuation == Continuation::GuiCreate && signed32(value) == -1)) {
        return erase_with_releases(0);
    } else if (gui_.windows.at(handle).style & 0x10000000U) {
        // 非模態對話框（WM_INITDIALOG 之後）等已帶 WS_VISIBLE 的視窗；CreateWindowEx 建立中的視窗此時樣式不含 WS_VISIBLE。
        gui_.windows.at(handle).visible = true;
        if (native_gui_) show_native_window(handle, true);
        invalidate_window(handle,true);
    }
    // WS_VISIBLE 在 WM_SIZE／WM_MOVE 之後才套用（CreateWindowEx 最後的 ShowWindow）；建立期間 IsWindowVisible 為 FALSE。
    const auto show_created=[&](std::uint64_t window_handle){
        auto& window=gui_.windows.at(window_handle);if(!window.show_after_create)return;
        window.show_after_create=false;window.style|=0x10000000U;window.visible=true;
        if(native_gui_)show_native_window(window_handle,true);
        invalidate_window(window_handle,true);
    };
    if(frame.continuation==Continuation::GuiCreateShow){show_created(handle);complete_call(state,memory,result);return std::nullopt;}
    if(frame.continuation==Continuation::GuiCreate){auto& window=gui_.windows.at(handle);const auto proc=window.procedure;
        if(window.initial_size_pending && !window.show_after_create && !window.visible){complete_call(state,memory,result);return std::nullopt;}
        window.initial_size_pending=false;
        start_callbacks(state,memory,{{proc,{handle,5,0,(window.width&65535U)|((window.height&65535U)<<16)}},{proc,{handle,3,0,gui_move_lparam(window)}}},Continuation::GuiCreateShow,result);return std::nullopt;}
    if(gui_.windows.contains(handle))show_created(handle);
    complete_call(state,memory,result); return std::nullopt;
}
bool WindowsServices::dispatch_gui_modal_message(GuestState& state,GuestMemory& memory,std::uint64_t handle,const GuiMessage& msg) {
    const auto found=gui_.windows.find(handle);if(found==gui_.windows.end())return false;
    auto& dialog=found->second;
    // 計時器的 TimerProc（含執行緒計時器：視窗為 NULL）與 DispatchMessage 相同照常呼叫；模態迴圈不能丟棄。
    if(msg.message==0x113 && msg.lparam && (!msg.window || gui_.windows.contains(msg.window))){
        if(!handles(GuestAddress{msg.lparam}))memory.check(GuestAddress{msg.lparam},1,Access::Execute);
        GuestCallback callback{msg.lparam,{msg.window,0x113,msg.wparam,static_cast<std::uint32_t>(runtime_.clock_ticks/10000)}};
        callback.user_mode_callback=true;start_callbacks(state,memory,{std::move(callback)},Continuation::GuiModalDispatch,handle);return true;
    }
    const auto target=gui_.windows.find(msg.window);if(target==gui_.windows.end())return false;
    if(shell_dialog_message(state,memory,msg))return true;
    if(common_dialog_message(memory,msg))return false;
    if(msg.message>=0x100 && msg.message<=0x109){
        auto child=msg.window;for(std::size_t depth=0;child && depth<=gui_.windows.size();++depth){
            if(child==handle){
                if(!dialog.modal_message_buffer)dialog.modal_message_buffer=runtime_allocate(memory,{},48);
                gui_write_message(memory,dialog.modal_message_buffer,msg);
                const auto buffer=dialog.modal_message_buffer;
                GuestCallback dispatch=gui_.property_sheets.contains(handle)?
                    GuestCallback{dialog.procedure,{handle,0x475,0,buffer}}:
                    GuestCallback{resolve("user32.dll",target->second.unicode?"IsDialogMessageW":"IsDialogMessageA").value,{handle,buffer}};
                start_callbacks(state,memory,{std::move(dispatch)},Continuation::GuiModalDispatch,handle);return true;
            }
            const auto ancestor=gui_.windows.find(child);if(ancestor==gui_.windows.end())break;child=ancestor->second.parent;
        }
    }
    if(msg.window==handle && !dialog.procedure && !dialog.dialog_proc && (msg.message==0x111 || msg.message==0x10)){dialog.ended=true;dialog.dialog_result=msg.message==0x111?(msg.wparam&65535):gui_child(handle,2)?2:1;return false;}
    if((msg.message>=0x200 && msg.message<=0x208) || msg.message==0xa0 || msg.message==0x10012){
        // 模態對話框也經共用 SendMessage 路徑轉送 Tooltip；回到原本 modal continuation。
        start_callbacks(state,memory,{{resolve("user32.dll",target->second.unicode?"SendMessageW":"SendMessageA").value,{msg.window,msg.message,msg.wparam,msg.lparam}}},Continuation::GuiModalDispatch,handle);return true;
    }
    if(begin_gui_text_thunk(state,memory,msg,dialog.unicode,Continuation::GuiModalDispatch,handle))return true;
    if(default_gui_control(memory,msg,dialog.unicode))return false;
    const auto proc=target->second.procedure;
    if(!proc)return false;
    start_callbacks(state,memory,{{proc,{msg.window,msg.message,msg.wparam,msg.lparam}}},Continuation::GuiModalDispatch,handle);return true;
}
std::optional<std::uint32_t> WindowsServices::advance_gui_modal(GuestState& state,GuestMemory& memory,std::uint64_t handle){
    for(;;){
        const auto found=gui_.windows.find(handle);if(found==gui_.windows.end()){complete_call(state,memory,UINT64_MAX);return std::nullopt;}
        auto& dialog=found->second;
        if(!dialog.ended && dialog.modal_deadline && runtime_.clock_ticks>=dialog.modal_deadline){dialog.ended=true;dialog.dialog_result=32000;}
        if(dialog.ended && dialog.shell_delete){
            auto& operation=*dialog.shell_delete;
            if(!operation.result){
                const bool confirmed=dialog.dialog_result==1;
                operation.result=finish_shell_delete(memory,operation,confirmed);
                if(confirmed && *operation.result && !(operation.flags&0x400U) && native_gui_){
                    dialog.ended=false;dialog.title=u"無法刪除";dialog.default_id=1;present_gui(handle);
                    for(auto& [child,w]:gui_.windows)if(w.parent==handle){
                        if(gui_control_class(w)==u"static")w.title=u"刪除未完成（錯誤碼 "+utf8_to_utf16_lossy(std::to_string(*operation.result))+u"）。請檢查寫入權限、檔案是否使用中或路徑是否仍存在。";
                        else if(w.id==1){w.title=u"確定";w.style|=1U;}
                        else if(w.id==2){w.visible=false;w.style&=~0x10000000U;}
                        present_gui(child);
                    }
                }
            }
            dialog.dialog_result=*operation.result;
        }
        // 「檢視」（3）與清單（200）的通知（LBN_SELCHANGE 等）不結束憑證對話框；只有確定／取消／關閉才結束。
        if(dialog.ended && dialog.certificate_manager && (dialog.dialog_result==3 || dialog.dialog_result==200)){
            dialog.ended=false;dialog.dialog_result=0;show_certificate_selection(handle);continue;
        }
        if(dialog.ended && dialog.certificate_manager && dialog.certificate_manager->select){
            // 選取憑證：「確定」回清單所選項目的索引＋1，取消或關閉回 0。CERT_CONTEXT 參照由呼叫端的協程持有並自行釋放，
            // 對話框建立失敗或中途被銷毀時也就不會洩漏或把 -1 當成指標交出。
            auto& manager=*dialog.certificate_manager;
            if(!manager.resolved){
                std::int32_t selected=-1;for(const auto& [child,window]:gui_.windows)if(window.parent==handle && window.id==200)selected=window.selection;
                const bool chosen=dialog.dialog_result==1 && selected>=0 && static_cast<std::size_t>(selected)<manager.certificates.size();
                manager.resolved=true;dialog.dialog_result=chosen?static_cast<std::uint64_t>(selected)+1:0;
            }
        }
        else if(dialog.ended && dialog.certificate_manager)dialog.dialog_result=1; // 關閉憑證管理員即成功。
        if(dialog.ended && dialog.credential_prompt){
            if(!dialog.credential_prompt->result){
                const auto error=finish_credential_prompt(memory,handle,dialog.dialog_result==1);
                if(dialog.credential_prompt->legacy && dialog.dialog_result==1 && (error==2202 || error==122)){
                    dialog.ended=false;dialog.dialog_result=0;
                    for(auto& [child,w]:gui_.windows)if(w.parent==handle && w.id==0xffff && w.y==16){
                        w.title=error==2202?u"使用者名稱格式無效，請重新輸入。":u"輸入內容超過呼叫程式提供的緩衝區，請縮短後再試。";present_gui(child);
                    }
                    continue;
                }
                dialog.credential_prompt->result=error;
            }
            dialog.dialog_result=*dialog.credential_prompt->result;
        }
        if(dialog.ended){
            if(gui_.windows.contains(dialog.owner)){auto& owner=gui_.windows.at(dialog.owner);gui_set_window_enabled(owner,dialog.modal_owner_was_enabled);present_gui(dialog.owner);if(native_gui_ && owner.visible)show_native_window(dialog.owner,true);}
            std::vector<GuestCallback> callbacks;if(dialog.procedure)callbacks={{dialog.procedure,{handle,2,0,0}},{dialog.procedure,{handle,0x82,0,0}}};
            start_callbacks(state,memory,std::move(callbacks),Continuation::GuiModalEnd,handle);return std::nullopt;
        }
        if(dispatch_gui_send(state,memory,handle))return std::nullopt;
        // 先派送已排隊的訊息，避免讀入後續原生編輯並提早覆蓋尚未處理的操作。
        const bool input_pending=std::any_of(gui_.queue.begin(),gui_.queue.end(),[&](const auto& msg){return gui_message_matches(msg,threads_.current);});
        pump_gui(memory,false,input_pending?gui_native_poll_deferred:0);
        const auto queued=std::find_if(gui_.queue.begin(),gui_.queue.end(),[&](const auto& msg){return gui_message_matches(msg,threads_.current);});
        if(queued==gui_.queue.end()){ThreadWait wait;if(dialog.modal_deadline)wait.deadline=dialog.modal_deadline;wait_gui_input(state,memory,std::move(wait),handle);return std::nullopt;}
        const auto msg=*queued;remember_gui_message(memory,msg);consume_shell_message(msg);gui_.queue.erase(queued);
        if(msg.message==18){dialog.ended=true;dialog.dialog_result=UINT64_MAX;continue;}
        if(std::any_of(gui_.hooks.begin(),gui_.hooks.end(),[&](const auto& entry){const auto& hook=entry.second;return (hook.type==-1 || hook.type==6) && (!hook.thread || hook.thread==threads_.current);})) {
            if(!dialog.modal_message_buffer)dialog.modal_message_buffer=runtime_allocate(memory,{},48);
            dialog.modal_message=msg;gui_write_message(memory,dialog.modal_message_buffer,msg);
            if(start_gui_hooks(state,memory,6,0,0,dialog.modal_message_buffer,Continuation::GuiModalSystemFilter,handle) ||
               start_gui_hooks(state,memory,-1,0,0,dialog.modal_message_buffer,Continuation::GuiModalFilter,handle))return std::nullopt;
        }
        if(dispatch_gui_modal_message(state,memory,handle,msg))return std::nullopt;
    }
}
// invoke_gui 的描述項：登錄與處理函式放在同一個檔案（群組＝路由單位）。
std::span<const WindowsServiceDescriptor> gui_core_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        {"user32.dll", "RegisterClassW", 1},{"user32.dll", "RegisterClassExW", 1},{"user32.dll", "RegisterClassA", 1},{"user32.dll", "RegisterClassExA", 1},
        {"user32.dll", "CreateWindowExW", 12},{"user32.dll", "CreateWindowExA", 12},{"user32.dll", "DefWindowProcW", 4},{"user32.dll", "DefWindowProcA", 4},
        {"user32.dll", "ShowWindow", 2},{"user32.dll", "AnimateWindow", 3},{"user32.dll", "OpenIcon", 1},{"user32.dll", "UpdateWindow", 1},
        {"user32.dll", "DestroyWindow", 1},{"user32.dll", "PostQuitMessage", 1},{"user32.dll", "GetMessageW", 4},{"user32.dll", "GetMessageA", 4},
        {"internal-window", "NotifyDestruction", 1},
        {"user32.dll", "PeekMessageW", 5},{"user32.dll", "PeekMessageA", 5},{"user32.dll", "TranslateMessage", 1},{"user32.dll", "TranslateMessageEx", 2,0,0,2},{"user32.dll", "DispatchMessageW", 1},
        {"user32.dll", "DispatchMessageA", 1},{"user32.dll", "SendMessageTimeoutA",7},{"user32.dll", "SendMessageTimeoutW",7},{"user32.dll", "SendMessageW", 4},
        {"user32.dll", "SendMessageA", 4},{"user32.dll", "SendMessageCallbackA", 6},{"user32.dll", "SendMessageCallbackW", 6},{"user32.dll", "SendNotifyMessageA", 4},
        {"user32.dll", "SendNotifyMessageW", 4},{"user32.dll", "WaitMessage", 0},{"user32.dll", "PostThreadMessageW", 4},{"user32.dll", "PostThreadMessageA", 4},
        {"user32.dll", "PostMessageW", 4},{"user32.dll", "PostMessageA", 4},{"user32.dll", "BeginPaint", 2},{"user32.dll", "EndPaint", 2},
        {"user32.dll", "GetClientRect", 2},{"user32.dll", "InvalidateRect", 3},{"user32.dll", "InvalidateRgn", 3},{"user32.dll", "GetWindowLongPtrW", 2},
        {"user32.dll", "SetWindowLongPtrW", 3},{"user32.dll", "GetWindowLongPtrA", 2},{"user32.dll", "SetWindowLongPtrA", 3},{"user32.dll", "LoadCursorW", 2},
        {"user32.dll", "LoadCursorA", 2},{"user32.dll", "GetSystemMetrics", 1},{"gdi32.dll", "GetStockObject", 1},{"gdi32.dll", "CreateSolidBrush", 1},
    };return table;
}
std::optional<std::uint32_t> WindowsServices::invoke_gui(GuestState& state, GuestMemory& memory, const WindowsServiceDescriptor& service) {
    if(service.symbol.starts_with("DefWindowProc")){
        const WindowsCall call(state,memory,service);
        const auto message=static_cast<std::uint32_t>(call(1));
        if(message==0x317 || message==0x318)return invoke_window_print_message(state,memory,service);
    }
    if(service.symbol=="NotifyDestruction"){
        return nested_continuation(state,memory,"NotifyDestruction",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);
            const auto handle=call(0);
            const auto destroy=resolve("user32.dll","DestroyWindow").value;
            const auto send=resolve("user32.dll","SendMessageW").value;
            // 每一階段都重查視窗程序與親屬關係。回呼可以銷毀、改掛或重新 subclass 其他視窗。
            const auto notify=[&](std::uint32_t message)->service_callback::Task<bool>{
                const auto self=gui_.windows.find(handle);
                if(self==gui_.windows.end())co_return false;
                const auto& w=self->second;
                if(w.procedure && (!w.builtin || w.mdi || stock_gui_class(w.procedure).empty()))
                    (void)co_await service_callback::call(w.procedure,{handle,message,0,0});
                co_return gui_.windows.contains(handle);
            };
            for(const bool owned:{true,false}){
                if(!owned && !(co_await notify(2)))break; // WM_DESTROY 時仍可存取子視窗。
                std::vector<std::uint64_t> dependents;
                for(const auto& [child,w]:gui_.windows)
                    if(child!=handle && (owned?w.owner:w.parent)==handle)dependents.push_back(child);
                for(const auto child:dependents){
                    const auto found=gui_.windows.find(child);
                    if(found==gui_.windows.end() || found->second.destroying || (owned?found->second.owner:found->second.parent)!=handle)continue;
                    if(found->second.thread==threads_.current){
                        (void)co_await service_callback::call(destroy,{child});
                    }else if(owned){
                        found->second.owner=0;
                        publish_gui_window(child);
                    }else{
                        (void)co_await service_callback::call(send,{child,gui_destroy_child_message,handle,0});
                    }
                }
            }
            (void)co_await notify(0x82); // WM_NCDESTROY 在子視窗釋放後送出。
            call.return_to(s,1);
            co_return std::nullopt;
        });
    }
    if(service.symbol=="InvalidateRect" || service.symbol=="InvalidateRgn")return invoke_graphics_compat(state,memory,service);
    const bool sends_message=service.symbol.starts_with("SendMessage") || service.symbol.starts_with("SendNotifyMessage");
    const bool post=service.symbol.starts_with("PostMessage");
    if(sends_message || post){
        const WindowsCall call(state,memory,service);
        if((service.symbol=="SendMessageA" || service.symbol=="SendMessageW") && call(0)==gui_.desktop && call(1)==0x7e){
            // 桌面是引擎持有的系統視窗，其矩形由同一份顯示快取提供。
            gui_area_cached_={};
            refresh_gui_areas();
            call.return_to(state,0);return std::nullopt;
        }
        const auto window=gui_.windows.find(gui_expand_short_window(gui_,call(0)));
        const auto target=window!=gui_.windows.end()?window->second.thread:call(0)?0:threads_.current;
        if(gui_.exiting_message_threads.contains(target)){
            call.return_to(state,post?1:0);return std::nullopt;
        }
    }
    if(invoke_remote_gui(state,memory,service))return std::nullopt;
    if(service.symbol.starts_with("SendMessageCallback") || service.symbol.starts_with("SendNotifyMessage") || service.symbol=="WaitMessage")return invoke_gui_async(state,memory,service);
    if(service.symbol=="ShowWindow" || service.symbol=="ShowWindowAsync"){
        const WindowsCall call(state,memory,service);
        const auto handle=call(0);
        const auto command=static_cast<std::uint32_t>(call(1));
        if(handle==0xffff || handle==UINT64_MAX || handle==UINT32_MAX){
            last_error_=87;call.return_to(state,0);return std::nullopt;
        }
        const auto target=gui_.windows.find(handle);
        const bool remote=target==gui_.windows.end();
        if(remote || target->second.thread!=threads_.current){
            if(service.symbol=="ShowWindow" && (command==0 || command==5)){
                const auto shared=remote?shared_gui_window(handle):std::nullopt;
                if((!remote || shared) && (remote?bool(shared->visible):target->second.visible)==(command==5)){
                    call.return_to(state,command==5);return std::nullopt;
                }
            }
            const auto send=service.symbol=="ShowWindow"?"SendMessageW":remote?"PostMessageW":"SendNotifyMessageW";
            if(!handle){last_error_=1400;call.return_to(state,0);return std::nullopt;}
            start_callbacks(state,memory,{{resolve("user32.dll",send).value,{handle,gui_show_window_message,command,0}}},Continuation::ReturnCallback);
            return std::nullopt;
        }
        if(service.symbol=="ShowWindowAsync")return invoke_gui(state,memory,{"user32.dll","ShowWindow",2});
    }
    if(intercept_gui_cbt(state,memory,service))return std::nullopt;
    if(invoke_remote_gui_message(state,memory,service))return std::nullopt;
    const WindowsCall arg(state, memory, service); const auto symbol = service.symbol;
    const auto dword = [&](unsigned index) { return static_cast<std::uint32_t>(arg(index)); };
    const bool wide = symbol.ends_with('W');
    const auto string = [&](std::uint64_t pointer) { return !pointer ? std::u16string{} : wide ? read_utf16(memory, GuestAddress{pointer}) : ansi_to_utf16_lossy(read_ansi(memory, pointer)); };
    const auto fail = [&](std::uint32_t code) { last_error_ = code; };
    const auto dispatch = [&](const GuiMessage& msg, Continuation continuation = Continuation::ReturnCallback, std::uint64_t value = 0) {
        if(msg.message==15)detail::trace_gui_lifecycle("PaintDispatch",gui_,process_id(),threads_.current,msg.window);
        ++gui_.dispatched;
        if(begin_gui_text_thunk(state,memory,msg,wide,continuation,value))return;
        if((continuation==Continuation::Return || continuation==Continuation::ReturnCallback) && begin_gui_tooltip_relay(state,memory,msg,wide,continuation==Continuation::Return,value))return;
        if(msg.message==15){
            auto& window=gui_.windows.at(msg.window);window.internal_paint=false;
            if(window.procedure && (window.paint_frame || window.paint_erase)){
                std::vector<GuestCallback> callbacks;
                if(window.paint_frame)callbacks.push_back({window.procedure,{msg.window,0x85,1,0}});
                if(window.paint_erase)callbacks.push_back(gui_erase_callback(window.procedure,msg.window));
                window.paint_frame=false;
                callbacks.push_back({window.procedure,{msg.window,15,msg.wparam,msg.lparam}});
                start_callbacks(state,memory,std::move(callbacks),continuation,value);return;
            }
        }
        if(continuation==Continuation::Return || continuation==Continuation::ReturnCallback)if(const auto result=default_gui_control(memory,msg,wide)){complete_call(state,memory,continuation==Continuation::Return?value:*result);return;}
        const auto& window=gui_.windows.at(msg.window);auto procedure=window.procedure;
        if(!procedure){
            // 引擎內建的對話框與控制項沒有自己的視窗程序：須交給視窗程序的訊息（滑鼠的命中測試與啟用、非工作區、繪製等）由系統預設處理。
            // 模態對話框的關閉交給它自己的模態迴圈結束，不可當成一般視窗銷毀。
            if(msg.message==0x10 && window.modal){enqueue_gui_message(msg);complete_call(state,memory,continuation==Continuation::Return?value:0);return;}
            procedure=resolve("user32.dll",wide?"DefWindowProcW":"DefWindowProcA").value;
        }
        start_callbacks(state, memory, {{procedure, {msg.window, msg.message, msg.wparam, msg.lparam}}}, continuation, value);
    };
    std::uint64_t result = 0;
    if (symbol.starts_with("RegisterClass")) {
        const auto address = arg(0); const bool extended = symbol.starts_with("RegisterClassEx");const GuiClassAbi abi{x86_,extended};
        memory.check(GuestAddress{address}, abi.size, Access::Read);
        if (extended && memory.load(GuestAddress{address}, 32) != abi.size) fail(87);
        else if (memory.load(GuestAddress{address+abi.class_extra}, 32)>65536 || memory.load(GuestAddress{address+abi.window_extra}, 32)>65536)
            fail(87);
        else {
            const auto name = string(memory.load(GuestAddress{address+abi.name}, abi.pointer_bits));
            const auto procedure = memory.load(GuestAddress{address+abi.procedure}, abi.pointer_bits);
            if (name.empty() || !procedure) fail(87);
            else if (gui_class_record(name,false)) fail(1410);
            else if (gui_.classes.size() >= 256) fail(8);
            else {
                // 註冊只保存類別屬性；視窗程序在真正進入回呼時才檢查執行權限。
                const auto menu=memory.load(GuestAddress{address+abi.menu},abi.pointer_bits);
                const auto menu_name=menu>65535?string(menu):std::u16string{};
                result = gui_.next_atom++;
                gui_.classes.emplace(name, GuiClass{procedure, memory.load(GuestAddress{address+abi.instance}, abi.pointer_bits), memory.load(GuestAddress{address+abi.background}, abi.pointer_bits), static_cast<std::uint16_t>(result),static_cast<std::uint32_t>(memory.load(GuestAddress{address+abi.window_extra},32)),memory.load(GuestAddress{address+abi.cursor},abi.pointer_bits),memory.load(GuestAddress{address+abi.icon},abi.pointer_bits),extended?memory.load(GuestAddress{address+abi.small_icon},abi.pointer_bits):0,static_cast<std::uint32_t>(memory.load(GuestAddress{address+abi.style},32))});
                auto& registered=gui_.classes.at(name);registered.unicode=wide;
                registered.class_extra_size=static_cast<std::uint32_t>(memory.load(GuestAddress{address+abi.class_extra},32));registered.extra.resize(registered.class_extra_size);
                if(menu<=65535)registered.menu_ordinal=static_cast<std::uint16_t>(menu);
                else registered.menu_name=menu_name;

            }
        }
    } else if (symbol.starts_with("CreateWindowEx")) {
        auto class_name = arg(1) > 65535 ? string(arg(1)) : std::u16string{};
        auto found = arg(1) > 65535 ? std::find_if(gui_.classes.begin(),gui_.classes.end(),[&](const auto& item){return gui_class_record(class_name,false)==&item.second;}) : std::find_if(gui_.classes.begin(), gui_.classes.end(), [&](const auto& item) { return item.second.atom == arg(1); });
        auto builtin_name=class_name;for(auto& c:builtin_name)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c+32);
        const bool builtin=found==gui_.classes.end() && stock_gui_proc(builtin_name,wide)!=0;
        if (found == gui_.classes.end() && !builtin) fail(1407);
        else if (((arg(3)&0x40000000U) || (arg(0)&0x40U)) && arg(8)!=(x86_?UINT64_C(0xfffffffd):gui_message_parent) && arg(8)!=gui_.desktop && !gui_.windows.contains(arg(8))) fail(1400);
        else if (gui_.windows.size() >= 4096) fail(8);
        else {
            const auto width = static_cast<std::uint32_t>(arg(6)) == 0x80000000U ? 640U : static_cast<std::uint32_t>(arg(6));
            const auto height = static_cast<std::uint32_t>(arg(7)) == 0x80000000U ? 360U : static_cast<std::uint32_t>(arg(7));
            if (width > 8192 || height > 8192) { fail(87); }
            else {
                const auto handle = allocate_gui_window(); GuiWindow window;window.dpi_context=effective_dpi_context();if(const auto hosting=dpi_hosting_behavior_.find(threads_.current);hosting!=dpi_hosting_behavior_.end())window.dpi_hosting=hosting->second;window.nonclient_dpi_scaling=window.dpi_context==UINT64_MAX-3;window.thread=threads_.current;
                window.builtin=builtin;window.class_name=builtin?builtin_name:found->first;window.procedure = builtin?stock_gui_proc(builtin_name,wide):found->second.procedure;window.control_class=std::u16string(stock_gui_class(window.procedure));if(!window.control_class.empty())window.builtin=true;
                if(!builtin){window.class_atom=found->second.atom;window.extra.resize(found->second.extra_size);}
                else {const auto* cls=gui_class_record(builtin_name);window.class_atom=cls->atom;window.procedure=cls->procedure==stock_gui_proc(builtin_name,true)?stock_gui_proc(builtin_name,wide):cls->procedure;window.extra.resize(cls->extra_size);}window.title = arg(2)>65535?string(arg(2)):std::u16string{};
                window.parent=arg(8)==(x86_?UINT64_C(0xfffffffd):gui_message_parent)?gui_message_parent:((arg(3)&0x40000000U) || (arg(0)&0x40U)) && arg(8)!=gui_.desktop?arg(8):0;window.owner=window.parent || arg(8)==gui_.desktop?0:arg(8);window.id=arg(9);window.x=signed32(arg(4));window.y=signed32(arg(5));
                if(!window.parent){if(static_cast<std::uint32_t>(arg(4))==0x80000000U){window.x=80;window.y=80;}else if(static_cast<std::uint32_t>(arg(5))==0x80000000U)window.y=80;}
                if(!window.parent)window.menu=arg(9);
                window.enabled=(arg(3)&0x8000000U)==0;
                window.instance = arg(10); window.style = static_cast<std::uint32_t>(arg(3)); window.ex_style = static_cast<std::uint32_t>(arg(0));
                if(!window.parent && !window.owner && (gui_.process_default_layout&1U))window.ex_style|=0x400000U;
                if(window.parent && gui_.windows.contains(window.parent) && (gui_.windows.at(window.parent).ex_style&0x500000U)==0x400000U)window.ex_style|=0x400000U;
                window.initial_size_pending=(window.style&0xc0000000U)==0;
                if(gui_create_show_late() && (window.style&0x10000000U)){window.style&=~0x10000000U;window.show_after_create=true;}
                const bool combo=window.control_class==u"combobox" || window.control_class==u"comboboxex32";
                if(combo)window.combo_drop_height=height>24?height-24:100;
                bool owned_menu=false;
                if(!window.parent && !window.menu && !builtin && (found->second.menu_ordinal || !found->second.menu_name.empty())){
                    const auto& cls=found->second;
                    // 類別名稱已在註冊時複製；暫存名稱只用於資源查找。
                    std::vector<std::uint64_t> scratch;
                    try{
                        const auto name=cls.menu_ordinal?std::uint64_t{cls.menu_ordinal}:allocate_gui_scratch(memory,scratch,utf16_bytes(cls.menu_name));
                        const auto entry=gui_resource(memory,cls.instance,name,4,true);
                        if(!entry){release_gui_scratch(memory,state,scratch);fail(1814);arg.return_to(state,0);return std::nullopt;}
                        const auto* image=resource_image(entry,true);
                        window.menu=load_gui_menu(memory,image->base+memory.load(GuestAddress{entry},32),memory.load(GuestAddress{entry+4},32));
                        owned_menu=true;
                    }catch(...){release_gui_scratch(memory,state,scratch);throw;}
                    release_gui_scratch(memory,state,scratch);
                }
                gui_refresh_frame(window);const auto client=gui_client_size(width,combo && (window.style&3U)!=1U?24U:height,gui_frame_insets(window));window.width=client[0];window.height=client[1];
                if(const auto error=prepare_mdi_window(memory,window,arg(11),{dword(4),dword(5),dword(6),dword(7)})) {
                    if(owned_menu)destroy_gui_menu(window.menu);fail(error);arg.return_to(state,0);return std::nullopt;
                }
                GuiWindowCreation plan{handle,std::move(window),wide};plan.owned_menu=owned_menu;plan.parameter=arg(11);plan.class_pointer=arg(1);plan.name_pointer=arg(2);
                if(plan.window.mdi_child) {
                    plan.parameter_bytes.resize(x86_?36:56);
                    const unsigned unit=x86_?4:8,integers=x86_?12:24;
                    for(unsigned i=0;i<3;++i)for(unsigned j=0;j<unit;++j)plan.parameter_bytes[i*unit+j]=static_cast<std::uint8_t>(arg(i==0?1:i==1?2:10)>>(8*j));
                    for(unsigned i=0;i<5;++i)for(unsigned j=0;j<4;++j)plan.parameter_bytes[integers+4*i+j]=static_cast<std::uint8_t>(dword(i<4?i+4:3)>>(8*j));
                    for(unsigned j=0;j<unit;++j)plan.parameter_bytes[(x86_?32:48)+j]=static_cast<std::uint8_t>(arg(11)>>(8*j));
                }
                return start_gui_creation(state,memory,{std::move(plan)});
            }
        }
    } else if (symbol == "PostQuitMessage") {post_gui_quit(threads_.current,dword(0));}
    else if (symbol.starts_with("GetMessage") || symbol.starts_with("PeekMessage")) {
        const bool peek = symbol.starts_with("PeekMessage");
        // PeekMessage 旗標：bit 0 PM_REMOVE、bit 1 PM_NOYIELD（不讓出，無作用），高 16 位元為 PM_QS_* 的佇列類別遮罩（0 為全部，
        // 類別同 GetQueueStatus 的 gui_queue_category）。遮罩只篩選取出的訊息；送出訊息一律先處理，PM_QS_SENDMESSAGE 單獨使用
        // 時只處理送出訊息並回傳 FALSE。原本旗標大於 1 一律回 ERROR_INVALID_PARAMETER，送出訊息也不處理。
        const auto flags=peek?dword(4):1U;const bool remove=!peek || (flags&1U);const auto categories=flags>>16;
        const auto selected=[&](const GuiMessage& message){return !categories || (gui_queue_category(message)&categories);};
        if(remove)retire_shell_messages(memory);
        if ((arg(1) && arg(1) != (x86_?UINT32_MAX:UINT64_MAX) && (!gui_.windows.contains(arg(1)) || gui_.windows.at(arg(1)).thread!=threads_.current)) || dword(2) > 65535 || dword(3) > 65535 || (peek && ((flags&0xfffcU) || (categories&~0x1dffU)))) { fail(87); result = peek ? 0 : UINT32_MAX; }
        else {
            memory.check(GuestAddress{arg(0)}, x86_?28:48, Access::Write);
            for (;;) {
                if(dispatch_gui_send(state,memory))return std::nullopt;
                const bool input_pending=std::any_of(gui_.queue.begin(),gui_.queue.end(),[&](const auto& msg){return gui_message_matches(msg,threads_.current,arg(1),dword(2),dword(3)) && selected(msg);});
                pump_gui(memory,false,input_pending?gui_native_poll_deferred:0);
                // 宿主 pump 可能產生新的 sent 通知，須先交給 WNDPROC 再回傳 Peek／Get。
                if(dispatch_gui_send(state,memory))return std::nullopt;
                for(auto& message:gui_.queue)if(gui_message_matches(message,threads_.current))message.queue_seen=true;
                // 保留同來源的 FIFO；明確 PostMessage 的 WM_PAINT/WM_TIMER 仍是 posted。
                auto found=gui_.queue.end();
                for(auto it=gui_.queue.begin();it!=gui_.queue.end();++it)
                    if(gui_message_matches(*it,threads_.current,arg(1),dword(2),dword(3)) && selected(*it) &&
                       (found==gui_.queue.end() || gui_retrieval_priority(it->queue_priority)<gui_retrieval_priority(found->queue_priority)))found=it;
                if (found != gui_.queue.end()) {
                    // 協調者本地的 Peek／GetMessage：這條執行緒的鍵盤、滑鼠掛勾與 WM_QUEUESYNC 的 CBT hook 要反覆進出回呼，在改動佇列與
                    // 輸入狀態前交回完整路徑重做。GETMESSAGE hook 在取出後只呼叫一次，確認目標與堆疊可用後直接在本地啟動。
                    // 裝在其他執行緒的掛勾不會執行；沒有符合的訊息時 Windows 不呼叫這些 hook，照常本地完成（見 run_plain_local）。
                    if(local_plain_service_ && !gui_.hooks.empty()){
                        const auto input=found->hook_stage==3?0:gui_input_hook_type(*found,false);
                        if((input && gui_hook_installed(input)) || (remove && found->message==0x23 && gui_hook_installed(5)))throw LocalServiceRefused{};
                        if(const auto retrieved=gui_hook_procedure(3);retrieved && !local_callback_ready(state,memory,retrieved))throw LocalServiceRefused{};
                    }
                    // 鍵盤與滑鼠掛勾先於取出：非零結果丟棄這筆輸入；通過後重新執行本 API 才交給呼叫端。
                    if(!gui_.hooks.empty() && found->hook_stage!=3)
                        if(const auto type=gui_input_hook_type(*found,false);type && start_gui_input_hook(state,memory,*found,type,remove))return std::nullopt;
                    found->hook_stage=0;foreground_idle_notified_.erase(threads_.current);
                    if(remove){
                        consume_gui_input(*found);consume_shell_message(*found);
                    }
                    remember_gui_message(memory,*found);
                    if(!wide && found->ansi_lparam){
                        auto output=*found;output.lparam=output.ansi_lparam;
                        gui_write_message(memory,arg(0),output);
                    }else gui_write_message(memory,arg(0),*found);
                    result = peek || found->message != 18 ? 1 : 0;
                    const bool queuesync=found->message==0x23 && remove;
                    if (remove) gui_.queue.erase(found);
                    local_callback_start_=local_callback_frames_; // 已在移出佇列前確認可啟動。
                    if(start_gui_hooks(state,memory,3,0,remove?1U:0U,arg(0),Continuation::GuiRetrievedMessage,result|(queuesync?2U:0U),wide))return std::nullopt;
                    if(queuesync && start_gui_hooks(state,memory,5,2,0,0,Continuation::Return,result))return std::nullopt;
                    break;
                }
                if (!gui_.windows.empty()) report_child_input_idle();
                // 剛抽過宿主事件（pump_gui 未延後原生輪詢）仍沒有符合的訊息：期限內 worker 可在訊息來源全空時直接回 FALSE。
                if (peek) {gui_peek_idle_until_=detail::monotonic_ticks()+10000;break;}
                // 協調者本地的 GetMessage 不能阻塞：尚未取走任何訊息，交回完整路徑登記 GUI 等待。
                if(local_plain_service_)throw LocalServiceRefused{};
                // 前景執行緒即將閒置；掛勾返回後重新執行本 API，沒有新訊息才真正等待。
                if(!gui_.hooks.empty() && gui_hook_installed(11) && !foreground_idle_notified_.contains(threads_.current)){
                    const auto active=gui_.windows.find(gui_.active);
                    if(active!=gui_.windows.end() && active->second.thread==threads_.current){
                        foreground_idle_notified_.insert(threads_.current);
                        if(start_gui_hooks(state,memory,11,0,0,0,Continuation::GuiInputHook))return std::nullopt;
                    }
                }
                ThreadWait wait;wait.gui_window=arg(1);wait.gui_min=dword(2);wait.gui_max=dword(3);
                wait_gui_input(state,memory,std::move(wait));return std::nullopt;
            }
        }
    } else if (symbol == "TranslateMessage" || symbol=="TranslateMessageEx") {
        const auto msg=gui_read_message(memory,arg(0));
        const auto flags=symbol=="TranslateMessageEx"?dword(1):0U;
        if(flags&~7U)fail(1004);
        else if(gui_.queue.size()>=9998)fail(1816);else result=translate_gui_key(msg,flags)?1:0;
    } else if (symbol.starts_with("DispatchMessage")) {
        auto msg = gui_read_message(memory, arg(0));
        if(local_plain_service_){
            if(!local_dispatch_ready(state,memory,msg,wide))throw LocalServiceRefused{};
            local_callback_start_=true;
        }
        trace_gui_input(trace_services_,"dispatch",msg,threads_.current,runtime_.clock_ticks);
        // VK_PACKET 的 MSG 高字承載 UTF-16；傳給 WNDPROC 時恢復正常按鍵旗標。
        if(msg.wparam==0xe7 && (msg.message==0x100 || msg.message==0x101 || msg.message==0x104 || msg.message==0x105))msg.lparam=(msg.lparam&65535U)|((msg.message==0x104 || msg.message==0x105)?0x20000000U:0)|((msg.message==0x101 || msg.message==0x105)?0xc0000000U:0);
        if(msg.message==0x1000a)return begin_gui_main_menu(state,memory,msg);
        if(msg.message==0x113 && msg.lparam){
            if(!handles(GuestAddress{msg.lparam}))memory.check(GuestAddress{msg.lparam},1,Access::Execute);
            GuestCallback callback{msg.lparam,{msg.window,0x113,msg.wparam,static_cast<std::uint32_t>(runtime_.clock_ticks/10000)}};
            callback.user_mode_callback=true;start_callbacks(state,memory,{std::move(callback)},Continuation::Return,0);return std::nullopt;
        }
        if (gui_.windows.contains(msg.window)) { const UnhookedMessage posted(*this,msg.message);dispatch(msg); return std::nullopt; }
        if(msg.window)fail(1400);
    } else if(symbol.starts_with("PostThreadMessage")) {
        const auto id=thread_from_identifier(dword(0));const auto thread=threads_.items.find(id);
        if(gui_.exiting_message_threads.contains(id))result=1;
        else if(thread==threads_.items.end() || thread->second.status==ThreadStatus::Exited || !gui_.message_threads.contains(id))fail(1444);
        else if(gui_.queue.size()>=10000)fail(1816);
        else {GuiMessage message{0,arg(2),arg(3),dword(1)};message.thread=id;enqueue_gui_message(message);result=1;}
    } else if(symbol.starts_with("SendMessageTimeout")){
        const auto flags=dword(4);const GuiMessage message{arg(0),arg(2),arg(3),dword(1)};
        if(flags&~0x2bU)fail(87);
        else if(arg(0)==0xffff){
            // HWND_BROADCAST：依序送給本程序的所有頂層視窗（不含子視窗與訊息專用視窗），結果值取最後一個；跨程序視窗尚無共用 broker，不在範圍內。
            if(arg(6))memory.check(GuestAddress{arg(6)},x86_?4:8,Access::Write);
            std::vector<GuestCallback> sends;const auto target=resolve("user32.dll",wide?"SendMessageW":"SendMessageA").value;
            for(const auto handle:gui_broadcast_targets())sends.push_back({target,{handle,arg(1),arg(2),arg(3)}});
            if(sends.empty()){if(arg(6))memory.store(GuestAddress{arg(6)},x86_?32:64,0);result=1;}
            else {start_callbacks(state,memory,std::move(sends),Continuation::GuiSendTimeout);return std::nullopt;}
        }
        else {
            if(arg(6))memory.check(GuestAddress{arg(6)},x86_?4:8,Access::Write);
            if(route_gui_send(state,memory,message,wide,true,flags,dword(5),arg(6)))return std::nullopt;
            if(!gui_.windows.contains(arg(0)))fail(1400);
            else {start_callbacks(state,memory,{{resolve("user32.dll",wide?"SendMessageW":"SendMessageA").value,{arg(0),arg(1),arg(2),arg(3)}}},Continuation::GuiSendTimeout);return std::nullopt;}
        }
    } else if (symbol.starts_with("SendMessage") || symbol.starts_with("PostMessage")) {
        GuiMessage msg{gui_expand_short_window(gui_,arg(0)),arg(2),arg(3),static_cast<std::uint32_t>(arg(1))};if(!msg.window)msg.thread=threads_.current;
        if(msg.window==0xffff){
            // HWND_BROADCAST：本程序的所有頂層視窗各收一份（同 SendMessageTimeout 的範圍）；SendMessage 回傳最後一個結果。
            const auto targets=gui_broadcast_targets();
            if(symbol.starts_with("PostMessage")){if(gui_.queue.size()+targets.size()>10000)fail(1816);else {for(const auto handle:targets){auto copy=msg;copy.window=handle;enqueue_gui_message(copy);}result=1;}}
            else if(!targets.empty()){std::vector<GuestCallback> sends;const auto target=resolve("user32.dll",wide?"SendMessageW":"SendMessageA").value;
                for(const auto handle:targets)sends.push_back({target,{handle,arg(1),arg(2),arg(3)}});start_callbacks(state,memory,std::move(sends),Continuation::ReturnCallback);return std::nullopt;}
            arg.return_to(state,result);return std::nullopt;
        }
        if(msg.message==6 || msg.message==7 || msg.message==8 || msg.message==0x1f || msg.message==0x215)
            detail::trace_gui_lifecycle(symbol,gui_,process_id(),threads_.current,msg.window,(std::uint64_t{msg.message}<<32)|static_cast<std::uint32_t>(msg.lparam));
        if(symbol.starts_with("SendMessage") && route_gui_send(state,memory,msg,wide))return std::nullopt;
        if (msg.window && !gui_.windows.contains(msg.window)) fail(1400);
        else if (symbol.starts_with("PostMessage")) { if (gui_.queue.size() >= 10000) fail(1816); else { enqueue_gui_message(msg); result = 1; } }
        else if (msg.window) {
            // 同執行緒 SendMessage 的視窗程序框架：返回前 GetCurrentInputMessageSource 回報不可用。
            const auto depth=runtime_.callbacks.size();dispatch(msg);if(runtime_.callbacks.size()>depth)runtime_.callbacks.back().gui_sent_message=true;return std::nullopt;
        }
    } else if (symbol == "LoadCursorW" || symbol == "LoadCursorA") {
        return invoke_icon_api(state,memory,service);
    } else if (symbol == "GetSystemMetrics") {
        result=system_metric(memory,dword(0));
    } else if (symbol == "GetStockObject") {
        if (dword(0) > 19) throw HostCallFault("尚未支援此 GDI stock object"); result = 0xb000 + dword(0);
    } else if (symbol == "CreateSolidBrush") {
        if (gui_.brushes.size() < 4096) { result = gui_.next_object++; gui_.brushes.emplace(result, static_cast<std::uint32_t>(arg(0))); }
    } else if (symbol == "DeleteObject") { result = gui_.brushes.erase(arg(0)) || (gui_.font_natives.erase(arg(0)),gui_.fonts.erase(arg(0))) ? 1 : 0; }
    else if(symbol=="GetClientRect" && arg(0)==gui_.desktop){
        memory.write(GuestAddress{arg(1)},std::array<std::uint8_t,16>{});
        const auto area=gui_screen_area();memory.store(GuestAddress{arg(1)+8},32,static_cast<std::uint32_t>(area[2]-area[0]));memory.store(GuestAddress{arg(1)+12},32,static_cast<std::uint32_t>(area[3]-area[1]));result=1;
    }
    else {
        const bool dc_call = symbol == "FillRect" || symbol.starts_with("TextOut") || symbol == "SetTextColor" || symbol == "SetBkMode";
        const auto handle = dc_call && arg(0) >= dc_base ? arg(0) - dc_base : arg(0);
        const auto found = gui_.windows.find(handle);
        if (found == gui_.windows.end()) fail(dc_call ? 6 : 1400);
        else {
            auto& window = found->second;
            if(symbol=="AnimateWindow"){
                // AW_HIDE=0x10000、AW_ACTIVATE=0x20000、AW_SLIDE=0x40000、AW_BLEND=0x80000、AW_CENTER=0x10；方向旗標 0xf。
                // 逐幀動畫只影響過程畫面，最終顯示／啟用狀態與 Windows 相同（SW_HIDE／SW_SHOW／SW_SHOWNA），透過 ShowWindow 共用流程。
                const auto flags=dword(2);const bool hide=flags&0x10000U,blend=flags&0x80000U,center=flags&0x10U;
                const bool child=(window.style&0x40000000U)!=0;
                if((flags&~0xf001fU) || (blend && (center || child)) || (!blend && !center && !(flags&0xfU)))fail(87);
                else if(hide?!window.visible:window.visible)result=0;
                else {start_callbacks(state,memory,{{resolve("user32.dll","ShowWindow").value,{handle,hide?0U:flags&0x20000U?5U:8U}}},Continuation::Return,1);return std::nullopt;}
            } else if (symbol == "OpenIcon") {
                if(window.show_command!=2)result=1;
                else {start_callbacks(state,memory,{{resolve("user32.dll","SendMessageW").value,{handle,0x13,0,0}}},Continuation::GuiOpenIcon,handle);return std::nullopt;}
            } else if (symbol == "ShowWindow") {
                detail::trace_gui_lifecycle(symbol,gui_,process_id(),threads_.current,handle,dword(1));
                auto command=dword(1);
                if(runtime_.startup_show!=UINT32_MAX && (!runtime_.startup_show_used || command==10)){command=runtime_.startup_show==10?1:runtime_.startup_show;runtime_.startup_show_used=true;}
                else if(command==10)command=1;
                if(command>11){fail(87);}
                else {
                    result=window.visible?1:0;const auto previous=window.show_command;
                    const bool minimize=command==2 || command==6 || command==7 || command==11;
                    auto next=command==3?3U:minimize?2U:(command==1 || command==4 || command==9)?1U:previous;
                    if(command==9 && previous==2 && window.restore_maximized)next=3;
                    if(next!=previous){
                        if(previous==1)window.normal_rect=std::array<std::int32_t,4>{window.x,window.y,static_cast<std::int32_t>(window.width),static_cast<std::int32_t>(window.height)};
                        window.show_command=next;
                        if(next==2){
                            window.restore_maximized=previous==3;
                            const auto width=system_metric(memory,57),height=system_metric(memory,58);
                            const auto size=gui_client_size(width,height,gui_frame_insets(window));
                            if(gui_.windows.contains(window.parent)){
                                window.x=0;
                                window.y=static_cast<std::int32_t>(gui_.windows.at(window.parent).height)-static_cast<std::int32_t>(height);
                            }
                            window.width=size[0];window.height=size[1];
                        }
                        else if(next==3){
                            if(window.mdi_child && gui_.windows.contains(window.parent)){const auto& parent=gui_.windows.at(window.parent);const auto inset=gui_frame_insets(window);window.x=-static_cast<std::int32_t>(inset.left);window.y=-static_cast<std::int32_t>(inset.top);window.width=parent.width;window.height=parent.height;}
                            else {const auto area=gui_work_area();const auto size=gui_client_size(static_cast<std::uint32_t>(area[2]-area[0]),static_cast<std::uint32_t>(area[3]-area[1]),gui_frame_insets(window));window.x=area[0];window.y=area[1];window.width=size[0];window.height=size[1];}
                        }
                        else if(window.normal_rect){const auto& r=*window.normal_rect;window.x=r[0];window.y=r[1];window.width=static_cast<std::uint32_t>(r[2]);window.height=static_cast<std::uint32_t>(r[3]);}
                    }
                    if(next==2){
                        if(window.placement_restore_maximized)window.restore_maximized=true;
                        if(window.min_position!=std::array<std::int32_t,2>{-1,-1}){
                            window.x=window.min_position[0];window.y=window.min_position[1];
                        }
                    }
                    window.placement_restore_maximized=false;
                    window.show_command=next;window.visible=command!=0;
                    window.style=(window.style&~0x31000000U)|(window.visible?0x10000000U:0U)|(next==2?0x20000000U:next==3?0x01000000U:0U);
                    present_gui(handle);if(native_gui_)show_native_window(handle,window.visible,command!=4 && command!=7 && command!=8);
                    if(window.visible && next!=2)invalidate_window(handle,next!=previous || result==0);
                    // 第一次顯示時 WM_SIZE／WM_MOVE 由 ShowWindow 直接送出，WINDOWPOS 不再重複帶大小與位置。
                    const bool initial_size=window.visible && window.initial_size_pending;window.initial_size_pending=false;
                    const bool shown=(result!=0)!=window.visible;
                    std::vector<GuestCallback> callbacks;
                    if(next!=previous || shown)append_window_state(callbacks,handle,previous,0x14U|(next!=previous?0x8020U:0U)|
                        (next==previous || initial_size?3U:0U)|(shown?window.visible?0x40U:0x80U:0U));
                    if(initial_size && window.procedure){const auto packed=next==2?0:(window.width&65535U)|((window.height&65535U)<<16);
                        callbacks.push_back({window.procedure,{handle,5,next==2?1U:next==3?2U:0U,packed}});callbacks.push_back({window.procedure,{handle,3,0,gui_move_lparam(window)}});}
                    if(!callbacks.empty()){start_callbacks(state,memory,std::move(callbacks),Continuation::Return,result);return std::nullopt;}
                }
            } else if (symbol == "DestroyWindow") { detail::trace_gui_lifecycle(symbol,gui_,process_id(),threads_.current,handle);if(window.thread!=threads_.current)fail(5);else {destroy_window(state,memory,handle,false);return std::nullopt;} }
            else if (symbol == "UpdateWindow") {
                result = 1;
                if (window.invalid) { std::erase_if(gui_.queue, [&](const auto& msg) { return msg.window == handle && msg.message == 15; }); dispatch({handle, 0, 0, 15}, Continuation::Return, 1); return std::nullopt; }
            } else if (symbol.starts_with("DefWindowProc")) {
                if(window.mdi && dispatch_mdi_client(state,memory,{handle,arg(2),arg(3),dword(1)},wide))return std::nullopt;
                if(dword(1)==0x1f){
                    gui_cancel_window_menu(gui_,handle);
                    if(gui_.capture==handle){start_callbacks(state,memory,{{resolve("user32.dll","ReleaseCapture").value,{}}},Continuation::Return,0);return std::nullopt;}
                }
                if(dword(1)==0xff)release_raw_input(arg(3));
                if(begin_gui_control(state,memory,{handle,arg(2),arg(3),dword(1)},wide))return std::nullopt;
                if(dword(1)==0x18 && arg(3) && window.owner && (arg(2)?!window.visible && window.owned_popup_hidden:window.visible)){
                    // ShowOwnedPopups：SW_PARENTCLOSING 隱藏並記錄，SW_PARENTOPENING 只恢復先前因擁有者而隱藏的視窗。
                    window.owned_popup_hidden=!arg(2);
                    start_callbacks(state,memory,{{resolve("user32.dll","ShowWindow").value,{handle,arg(2)?4U:0U}}},Continuation::Return,0);return std::nullopt;
                }
                if (dword(1) == 0x13 || dword(1) == 0x81 || dword(1)==0x86) result = 1;
                else if(dword(1)>=0x245 && dword(1)<=0x247 && promote_pointer_message(handle,arg(2),dword(1)))result=0;
                else if(dword(1)==0x84)result=gui_window_hit(gui_,handle,static_cast<std::int16_t>(arg(3)),static_cast<std::int16_t>(arg(3)>>16));
                else if(dword(1)==0x21){
                    if(window.parent && gui_.windows.contains(window.parent)){
                        start_callbacks(state,memory,{{resolve("user32.dll",wide?"SendMessageW":"SendMessageA").value,{window.parent,0x21,arg(2),arg(3)}}},Continuation::ReturnCallback,0);return std::nullopt;
                    }
                    result=(window.ex_style&0x08000000U)?3U:1U;
                }
                else if(dword(1)==0x319){
                    // WM_APPCOMMAND：子視窗交給父視窗，頂層視窗未處理時通知 Shell hook（HSHELL_APPCOMMAND）。
                    if(window.parent && window.parent!=gui_message_parent && gui_.windows.contains(window.parent)){
                        start_callbacks(state,memory,{{resolve("user32.dll",wide?"SendMessageW":"SendMessageA").value,{window.parent,0x319,arg(2),arg(3)}}},Continuation::ReturnCallback,0);return std::nullopt;
                    }
                    notify_shell_hook(12,arg(3),window.desktop_object);result=0;
                }
                else if(dword(1)==6 && (dword(2)&65535U) && !(dword(2)>>16) && gui_root_window(gui_.focus)!=handle){
                    start_callbacks(state,memory,{{resolve("user32.dll","SetFocus").value,{handle}}},Continuation::Return,0);return std::nullopt;
                }
                else if(dword(1)==0xa1 || dword(1)==0xa3){
                    const auto hit=dword(2);std::uint32_t command=0;
                    if(hit==2)command=dword(1)==0xa3 && (window.style&0x10000U)?(window.show_command==3?0xf120U:0xf030U):0xf012U;
                    else if(hit>=10 && hit<=17){static constexpr unsigned edges[]{1,2,3,4,5,6,7,8};command=0xf000U|edges[hit-10];}
                    else if(hit==20)command=0xf060U;else if(hit==8)command=0xf020U;else if(hit==9)command=window.show_command==3?0xf120U:0xf030U;
                    if(command){start_callbacks(state,memory,{{resolve("user32.dll",wide?"SendMessageW":"SendMessageA").value,{handle,0x112,command,arg(3)}}},Continuation::Return,0);return std::nullopt;}
                }
                else if(dword(1)==0x83){
                    memory.check(GuestAddress{arg(3)},arg(2)?(x86_?52U:56U):16U,Access::Write);
                    const auto f=gui_default_frame_insets(window);
                    const auto left=signed32(memory.load(GuestAddress{arg(3)},32)),top=signed32(memory.load(GuestAddress{arg(3)+4},32));
                    const auto right=signed32(memory.load(GuestAddress{arg(3)+8},32)),bottom=signed32(memory.load(GuestAddress{arg(3)+12},32));
                    const auto x=std::min<std::int64_t>(right,std::int64_t{left}+f.left),y=std::min<std::int64_t>(bottom,std::int64_t{top}+f.top);
                    const std::array<std::int64_t,4> rect{x,y,std::max<std::int64_t>(x,std::int64_t{right}-f.right),std::max<std::int64_t>(y,std::int64_t{bottom}-f.bottom)};
                    for(unsigned j=0;j<4;++j)memory.store(GuestAddress{arg(3)+4*j},32,static_cast<std::uint32_t>(rect[j]));
                    result=arg(2)?0x300U:0U;
                }
                else if(dword(1)==0x112){
                    const auto command=dword(2)&0xfff0U;
                    if(command==0xf010 || command==0xf000)return begin_gui_move_size(state,memory,handle,dword(2),arg(3));
                    if(command==0xf060){
                        const auto close=window.procedure?window.procedure:resolve("user32.dll",wide?"SendMessageW":"SendMessageA").value;
                        start_callbacks(state,memory,{{close,{handle,0x10,0,0}}},Continuation::Return,0);return std::nullopt;}
                    if(command==0xf120){state.reg(Gpr::Rdx)=9;return invoke_gui(state,memory,{"user32.dll","ShowWindow",2});}
                    if(command==0xf020 || command==0xf030){state.reg(Gpr::Rdx)=command==0xf020?2:3;return invoke_gui(state,memory,{"user32.dll","ShowWindow",2});}
                }
                else if (dword(1) == 0x10) { destroy_window(state, memory, handle, true); return std::nullopt; }
                else if (dword(1) == 0x47) {
                    memory.check(GuestAddress{arg(3)},x86_?28:40,Access::Read);const auto flags=memory.load(GuestAddress{arg(3)+(x86_?24:32)},32);
                    const auto proc=window.procedure;std::vector<GuestCallback> callbacks;
                    if(proc && !(flags&2))callbacks.push_back({proc,{handle,3,0,gui_move_lparam(window)}});
                    if(!(flags&1))window.initial_size_pending=false;
                    if(proc && !(flags&1))callbacks.push_back({proc,{handle,5,window.show_command==2?1U:window.show_command==3?2U:0U,window.show_command==2?0:(window.width&65535U)|((window.height&65535U)<<16)}});
                    start_callbacks(state,memory,std::move(callbacks),Continuation::Return,0);return std::nullopt;
                }
                else if (dword(1) == 15) { window.invalid = false;window.update_region.reset();window.paint_erase=false;window.internal_paint=false; std::erase_if(gui_.queue, [&](const auto& msg) { return msg.window == handle && msg.message == 15; }); }
                else if(dword(1)==0x14){
                    const auto* cls=gui_class_record(window.class_name);
                    if(cls && cls->background){
                        const auto scratch=allocate_heap(memory,16);if(!scratch){fail(8);complete_call(state,memory,0);return std::nullopt;}
                        memory.write(GuestAddress{scratch},std::array<std::uint8_t,16>{});
                        memory.store(GuestAddress{scratch+8},32,window.width);memory.store(GuestAddress{scratch+12},32,window.height);
                        start_callbacks(state,memory,{{resolve("user32.dll","FillRect").value,{arg(2),scratch,cls->background}}},Continuation::ReturnCallbackFreeHeap,scratch);return std::nullopt;
                    }
                }
                else if(const auto control=gui_control_message(memory,{handle,arg(2),arg(3),dword(1)},wide))result=*control;
                else if (dword(1) == 12) { window.title = string(arg(3)); present_gui(handle); result = 1; }
                else if(dword(1)==14)result=wide?window.title.size():utf16_to_ansi(window.title).size();
                else if(dword(1)==13 && dword(2)){
                    if(wide){const auto text=window.title.substr(0,dword(2)-1);memory.write(GuestAddress{arg(3)},utf16_bytes(text));result=text.size();}
                    else {auto text=utf16_to_ansi(window.title);text.resize(ansi_prefix_length(text,dword(2)-1));result=text.size();text.push_back(0);memory.write(GuestAddress{arg(3)},std::span(reinterpret_cast<const std::uint8_t*>(text.data()),text.size()));}
                }
            } else if (symbol == "GetClientRect") {
                memory.write(GuestAddress{arg(1)}, std::array<std::uint8_t, 16>{}); memory.store(GuestAddress{arg(1) + 8}, 32, window.width); memory.store(GuestAddress{arg(1) + 12}, 32, window.height); result = 1;
            } else if (symbol == "BeginPaint") {
                detail::trace_gui_lifecycle(symbol,gui_,process_id(),threads_.current,handle);
                const unsigned unit=x86_?4U:8U;const auto region=gui_update_region(window),client=gui_client_region(window);
                const auto bounds=gui_region_bounds(region);const bool erase=window.paint_erase && !region.empty();
                memory.write(GuestAddress{arg(1)},std::vector<std::uint8_t>(x86_?64:72));memory.store(GuestAddress{arg(1)},x86_?32:64,dc_base+handle);
                paint_gui_caret(memory,handle,true);
                memory.store(GuestAddress{arg(1)+unit},32,erase);
                for(unsigned i=0;i<4;++i)memory.store(GuestAddress{arg(1)+unit+4+i*4},32,static_cast<std::uint32_t>(bounds[i]));
                // 局部重繪必須留下先前命令；實體 raster 表面本來就保留像素。
                if(region==client && !region.empty())window.drawing.clear();
                window.invalid=false;window.update_region.reset();window.paint_erase=false;window.internal_paint=false;
                auto& dc=gui_.contexts[dc_base+handle];
                if(dc.window_frame){if(icm_profiles_)icm_profiles_->release_dc(dc_base+handle);dc=GuiDc{};gui_.dc_objects[dc_base+handle]=0xb011;}
                dc.application_clip.reset();dc.meta_clip.reset();dc.paint_clip=region;gui_refresh_dc_clip(dc);
                std::erase_if(gui_.queue,[&](const auto& msg){return msg.window==handle && msg.message==15;});result=dc_base+handle;
                if(erase && window.procedure){window.erasing=true;start_callbacks(state,memory,{{window.procedure,{handle,0x14,result,0}}},Continuation::GuiBeginPaint,arg(1));return std::nullopt;}
            } else if (symbol == "EndPaint") {
                detail::trace_gui_lifecycle(symbol,gui_,process_id(),threads_.current,handle);
                memory.check(GuestAddress{arg(1)}, x86_?64:72, Access::Read);
                if (memory.load(GuestAddress{arg(1)}, x86_?32:64) != dc_base + handle) throw HostCallFault("EndPaint 的 PAINTSTRUCT 不符合視窗");
                if (native_gui_) present_native_window(handle, window); ++gui_.paints; result = 1;
                auto& dc=gui_.contexts[dc_base+handle];dc.application_clip.reset();dc.meta_clip.reset();dc.paint_clip.reset();gui_refresh_dc_clip(dc);
                paint_gui_caret(memory,handle,false);
            } else if (symbol == "SetTextColor") { result = window.text_color; window.text_color = static_cast<std::uint32_t>(arg(1)); }
            else if (symbol == "SetBkMode") { if (dword(1) == 1 || dword(1) == 2) { result = window.background_mode; window.background_mode = static_cast<std::uint32_t>(arg(1)); } }
            else if (symbol == "FillRect") {
                const auto brush = arg(2); std::uint32_t color = 0;
                if (gui_.brushes.contains(brush)) color = gui_.brushes.at(brush);
                else if (brush == 0xb000 || brush == 6) color = 0xffffff;
                else if (brush == 0xb001) color = 0xc0c0c0; else if (brush == 0xb002) color = 0x808080; else if (brush == 0xb003) color = 0x404040;
                else if (brush == 0xb005) { complete_call(state,memory,1); return std::nullopt; }
                else if (brush != 0xb004) throw HostCallFault("FillRect brush 尚未支援");
                GuiDraw draw; draw.kind = GuiDraw::Kind::Fill; draw.color = color;
                draw.x = signed32(memory.load(GuestAddress{arg(1)}, 32)); draw.y = signed32(memory.load(GuestAddress{arg(1) + 4}, 32));
                draw.right = signed32(memory.load(GuestAddress{arg(1) + 8}, 32)); draw.bottom = signed32(memory.load(GuestAddress{arg(1) + 12}, 32));
                if (window.drawing.size() >= 4096) throw HostCallFault("GDI 繪圖命令超過上限");
                if (draw.right > draw.x && draw.bottom > draw.y) window.drawing.push_back(std::move(draw)); present_gui(handle); result = 1;
            } else if (symbol.starts_with("TextOut")) {
                if (dword(4) > 65536 || window.drawing.size() >= 4096) throw HostCallFault("GDI 繪圖資料超過上限");
                GuiDraw draw; draw.kind = GuiDraw::Kind::Text; draw.x = signed32(arg(1)); draw.y = signed32(arg(2)); draw.color = window.text_color;
                if (wide) for (std::uint64_t i = 0; i < dword(4); ++i) draw.text.push_back(static_cast<char16_t>(memory.load(GuestAddress{arg(3) + i * 2}, 16)));
                else { std::string text; for (std::uint64_t i = 0; i < dword(4); ++i) text.push_back(static_cast<char>(memory.load(GuestAddress{arg(3) + i}, 8))); draw.text = utf8_to_utf16_lossy(text); }
                window.drawing.push_back(std::move(draw)); present_gui(handle); result = 1;
            } else if (symbol.starts_with("GetWindowLongPtr") || symbol.starts_with("SetWindowLongPtr")) {
                const auto index = signed32(arg(1)); const bool set = symbol.starts_with("Set");
                const unsigned pointer_bytes=x86_?4:8;
                if(window.dialog && index==static_cast<std::int32_t>(pointer_bytes)){result=window.dialog_proc;if(set){if(arg(2) && !handles(GuestAddress{arg(2)}))memory.check(GuestAddress{arg(2)},1,Access::Execute);window.dialog_proc=arg(2);}}
                else if(index>=0 && static_cast<std::uint64_t>(index)+pointer_bytes<=window.extra.size()){
                    for(unsigned i=0;i<pointer_bytes;++i)result|=static_cast<std::uint64_t>(window.extra[static_cast<std::size_t>(index)+i])<<(i*8);
                    if(set)for(unsigned i=0;i<pointer_bytes;++i)window.extra[static_cast<std::size_t>(index)+i]=static_cast<std::uint8_t>(arg(2)>>(i*8));
                }
                else if (index == -21) { result = window.user_data; if (set) window.user_data = arg(2); }
                else if (index == -4) { result=gui_window_procedure(handle,wide);if(set){
                    auto procedure=arg(2);bool encoding=wide;const auto reference=gui_procedure_references_.find(procedure);
                    if(reference!=gui_procedure_references_.end()){procedure=reference->second.procedure;encoding=reference->second.wide;}
                    if(!handles(GuestAddress{procedure}))memory.check(GuestAddress{procedure},1,Access::Execute);window.procedure=procedure;window.unicode=encoding;publish_gui_window(handle);
                } }
                else if (index == -6) {result=window.instance;if(set)window.instance=arg(2);}
                else if (index == -8) {
                    // GWLP_HWNDPARENT：子視窗回傳父視窗，頂層視窗回傳擁有者。VCL 的 UpdateBounds 以此取得父視窗，
                    // 再把 GetWindowRect 的螢幕座標換回父視窗座標；回傳 0 會讓子控制項位置被存成螢幕座標而整塊偏移。
                    const bool child=(window.style&0x40000000U)!=0;
                    result=child?window.parent:window.owner;
                    if(set){
                        // 子視窗依 Windows 行為改變父視窗（與 SetParent 同一流程）；頂層視窗改變擁有者。
                        if(child)result=nested_service(state,memory,"user32.dll","SetParent",{handle,arg(2)});
                        else {
                            auto owner=arg(2);if(owner==gui_.desktop)owner=0;
                            bool cycle=owner==handle;
                            for(auto cursor=owner;cursor && !cycle;){const auto next=gui_.windows.find(cursor);if(next==gui_.windows.end())break;cursor=next->second.owner;cycle=cursor==handle;}
                            if(owner && !gui_.windows.contains(owner)){fail(1400);result=0;}
                            else if(cycle){fail(87);result=0;}
                            else {window.owner=owner;present_gui(handle);}
                        }
                    }
                }
                else if (index == -12) {result=gui_menu_or_control_id(window);if(set){gui_menu_or_control_id(window)=arg(2);publish_gui_window(handle);}}
                else if (index == -16 || index == -20) {
                    result=index==-16?window.style:window.ex_style;
                    if(set){
                        if(gui_.control_operations.size()>=128)throw HostCallFault("視窗樣式回呼超過上限");
                        // 保留舊 nonclient 快取，FRAMECHANGED 再套用新的框架幾何。
                        if(!window.frame_insets)gui_refresh_frame(window);
                        GuiControlOperation operation;operation.thread=threads_.current;operation.wide=wide;
                        operation.message={handle,static_cast<std::uint64_t>(static_cast<std::int64_t>(index)),0,0x7c};
                        operation.style=GuiControlOperation::Style{index,static_cast<std::uint32_t>(result),false};
                        if(gui_.control_notification_buffers.empty())operation.buffer=runtime_allocate(memory,{},gui_control_notification_bytes);
                        else {operation.buffer=gui_.control_notification_buffers.back();gui_.control_notification_buffers.pop_back();}
                        const auto buffer=operation.buffer,token=gui_.next_object++;operation.message.lparam=buffer;
                        memory.store(GuestAddress{buffer},32,result);memory.store(GuestAddress{buffer+4},32,static_cast<std::uint32_t>(arg(2)));
                        gui_.control_operations.emplace(token,std::move(operation));
                        try{start_callbacks(state,memory,{{resolve("user32.dll",wide?"SendMessageW":"SendMessageA").value,{handle,0x7c,static_cast<std::uint64_t>(static_cast<std::int64_t>(index)),buffer}}},Continuation::GuiControlOperation,token);}
                        catch(...){discard_gui_control(token);throw;}
                        return std::nullopt;
                    }
                }
                else fail(1413);
            } else throw HostCallFault("尚未實作此 GUI 服務");
        }
    }
    arg.return_to(state, result); return std::nullopt;
}
}
