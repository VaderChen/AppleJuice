#include "ansi_codepage.hpp"
#include "gui_cursor_bounds.hpp"
#include "gui_listbox_scroll.hpp"
#include "x64arm/windows_services.hpp"
#include "x64arm/windows_geometry.hpp"
#include "x64arm/unicode.hpp"
#include "clipboard_formats.hpp"
#include "x64arm/windows_cpu_time.hpp"
#include <chrono>
#include <atomic>
#include <algorithm>
#include <bit>
#include <limits>
#include <set>

namespace x64arm {
namespace detail {
// 協調者上次向原生介面更新游標位置的時間（steady 奈秒）。worker 的 GetCursorInfo 在更新仍新鮮時直接讀 gui_ 狀態，見 cursor_info_worker_service。
std::atomic<std::uint64_t>& cursor_refresh_stamp() noexcept {static std::atomic<std::uint64_t> stamp{0};return stamp;}
std::uint64_t cursor_steady_ns() noexcept {return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());}
}
namespace {
std::int32_t signed_word(std::uint64_t value) {
    return std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(value));
}

}

std::uint64_t WindowsServices::allocate_gui_global(GuestMemory& memory,std::uint64_t size,std::uint32_t flags){
    if(size>output_limit || gui_.global_memory.size()>=65536)return 0;
    const auto address=size || !(flags&2)?allocate_heap(memory,size):0;
    if(!address && (size || !(flags&2)))return 0;
    const auto handle=flags&2?gui_.next_object++:address;
    try{gui_.global_memory.emplace(handle,GuiGlobalMemory{address,size,flags,0,false});}
    catch(...){if(address)(void)free_heap(memory,address,GuestState{});throw;}
    return handle;
}
void WindowsServices::release_gui_clipboard(GuestState& state,GuestMemory& memory){
    std::map<std::uint64_t,std::uint32_t> handles;
    for(const auto& [format,handle]:gui_.clipboard)if(handle && (format<0x200 || format>0x2ff))handles.try_emplace(handle,gui_.clipboard_types.contains(format)?gui_.clipboard_types.at(format):1U);
    for(const auto& [handle,type]:handles){
        if(type==16){gui_.bitmaps.erase(handle);gui_.palettes.erase(handle);rasters_.erase(handle);}
        else if(type==64)gui_.metafiles.erase(handle);
        else if(const auto block=gui_.global_memory.find(handle);block!=gui_.global_memory.end()){
            if(block->second.address)(void)free_heap(memory,block->second.address,state);
            gui_.global_memory.erase(block);
        }
    }
    gui_.clipboard.clear();gui_.clipboard_order.clear();gui_.clipboard_types.clear();gui_.clipboard_ole_entries.clear();
    gui_.clipboard_stale=false;++gui_.clipboard_ole_generation;
}

std::uint32_t WindowsServices::gui_station_atom(std::u16string_view name,std::uint32_t id,bool create){
    initialize_user_objects();
    const auto station=gui_.user_handles.at(gui_.station_handle).object;
    return clipboard_format_id(gui_,processes_ && runtime_.network.external_io?mapping_session():std::string{},
                               gui_.user_objects.at(station).name,name,id,create);
}

std::uint32_t WindowsServices::gui_registered_message(std::u16string_view name){
    if(name.empty()){last_error_=123;return 0;}
    if(name.front()==u'#' && name.size()>1 && std::all_of(name.begin()+1,name.end(),[](char16_t ch){return ch>=u'0' && ch<=u'9';})){
        std::uint16_t atom{};
        for(auto ch:name.substr(1))atom=static_cast<std::uint16_t>(atom*10+ch-u'0');
        if(atom && atom<0xc000)return atom;
        last_error_=87;return 0;
    }
    if(name.size()>255){last_error_=87;return 0;}
    const auto id=gui_station_atom(name,0);
    if(!id)last_error_=8;
    return id;
}

#include "gui_drag_insertion.inc"

std::optional<std::uint32_t> WindowsServices::invoke_gui_extra(
    GuestState& state, GuestMemory& memory, const WindowsServiceDescriptor& service) {
    const WindowsCall arg(state, memory, service);
    const auto symbol = service.symbol;
    const auto dword = [&](unsigned index) { return static_cast<std::uint32_t>(arg(index)); };
    std::uint64_t result = 0;
    const auto fail = [&](std::uint32_t error) { last_error_ = error; result = 0; };
    if(symbol=="SetProcessDefaultLayout" || symbol=="NtUserSetProcessDefaultLayout"){
        if(symbol=="SetProcessDefaultLayout" && (dword(0)&~1U)){last_error_=87;arg.return_to(state,0);return std::nullopt;}
        gui_.process_default_layout=dword(0);arg.return_to(state,1);return std::nullopt;
    }
    if(symbol=="GetProcessDefaultLayout" || symbol=="NtUserGetProcessDefaultLayout"){
        if(!arg(0)){last_error_=symbol=="GetProcessDefaultLayout"?87:998;arg.return_to(state,0);return std::nullopt;}
        try{memory.store(GuestAddress{arg(0)},32,gui_.process_default_layout);}
        catch(const MemoryFault&){last_error_=998;arg.return_to(state,0);return std::nullopt;}
        arg.return_to(state,1);return std::nullopt;
    }
    const auto cursor_access=[&](unsigned access){
        return interactive_station() && gui_.input_desktop==thread_desktop_object(threads_.current) &&
               (!gui_.station_handle || (gui_.user_handles.at(gui_.station_handle).access&access));
    };
    const auto ui_limits=job_ui_restrictions();
    if((symbol=="GetClipboardData" && (ui_limits&2U)) || ((symbol=="SetClipboardData" || symbol=="EmptyClipboard") && (ui_limits&4U))){
        fail(5);arg.return_to(state,0);return std::nullopt;
    }
    const auto release_clipboard=[&]{release_gui_clipboard(state,memory);};
    const auto allocate_global=[&](std::uint64_t size,std::uint32_t flags){return allocate_gui_global(memory,size,flags);};
    const auto global_text = [&](std::uint64_t handle, std::uint32_t format) -> std::optional<std::u16string> {
        const auto found = gui_.global_memory.find(handle);
        if (found == gui_.global_memory.end() || !found->second.address) return std::nullopt;
        const auto& block = found->second;
        if (format == 13) {
            std::u16string text;
            for (std::uint64_t i = 0; i + 1 < block.size; i += 2) {
                const auto c = static_cast<char16_t>(memory.load(GuestAddress{block.address + i}, 16));
                if (!c) return text;
                text.push_back(c);
            }
        } else if (format == 1) {
            std::string text;
            for (std::uint64_t i = 0; i < block.size; ++i) {
                const auto c = static_cast<char>(memory.load(GuestAddress{block.address + i}, 8));
                if (!c) return utf8_to_utf16_lossy(text); // 共用虛擬 ACP 為 UTF-8。
                text.push_back(c);
            }
        }
        return std::nullopt;
    };
    const auto cache_text = [&](std::uint32_t format, const std::u16string& text) -> std::uint64_t {
        std::vector<std::uint8_t> bytes;
        if (format == 13) bytes = utf16_bytes(text);
        else { const auto ansi = utf16_to_ansi(text); bytes.assign(ansi.begin(), ansi.end()); bytes.push_back(0); }
        const auto handle = allocate_global(bytes.size(), 2);
        if (handle) {
            auto& block = gui_.global_memory.at(handle);
            memory.write(GuestAddress{block.address}, bytes);
            block.clipboard_owned = true;
            gui_.clipboard[format] = handle;
        }
        return handle;
    };

    const bool open_clipboard=symbol=="OpenClipboard" || symbol=="NtUserOpenClipboard";
    if(open_clipboard || symbol=="EmptyClipboard" || symbol=="CloseClipboard" || symbol=="GetOpenClipboardWindow" ||
       symbol=="GetClipboardOwner" || symbol=="GetClipboardViewer" || symbol=="SetClipboardViewer" || symbol=="ChangeClipboardChain" ||
       symbol=="AddClipboardFormatListener" || symbol=="RemoveClipboardFormatListener" ||
       symbol=="GetClipboardSequenceNumber" || symbol=="GetUpdatedClipboardFormats" ||
       symbol=="CountClipboardFormats" || symbol=="EnumClipboardFormats" ||
       symbol=="IsClipboardFormatAvailable" || symbol=="GetPriorityClipboardFormat"){
        initialize_user_objects();
        if(!(gui_.user_handles.at(gui_.station_handle).access&4U)){
            fail(5);arg.return_to(state,symbol=="GetPriorityClipboardFormat"?UINT32_MAX:0);return std::nullopt;
        }
    }
    if(symbol.find("Clipboard")!=symbol.npos){refresh_clipboard();if(gui_.clipboard_stale){
        if(gui_.clipboard_ole_object){const auto retirement=release_com_proxy_owned(state,memory,{gui_.clipboard_ole_thread,gui_.clipboard_ole_object});if(retirement)queue_com_proxy_retirement(memory,retirement);gui_.clipboard_ole_object=gui_.clipboard_ole_thread=0;}
        release_clipboard();}}
    if(symbol=="EmptyClipboard" && gui_.clipboard_ole_object)return invoke_ole_clipboard(state,memory,{"internal-ole-clipboard","Empty",0});
    if(symbol=="GetClipboardData" && (gui_.clipboard_ole_object || gui_.clipboard_owner) && gui_.clipboard_open_thread==threads_.current &&
       (!gui_.clipboard.contains(dword(0)) || !gui_.clipboard.at(dword(0)))){
        const auto other=dword(0)==13?1U:dword(0)==1?13U:0;
        const bool offered=gui_.clipboard.contains(dword(0));
        if(offered || (other && gui_.clipboard.contains(other) && !gui_.clipboard.at(other)))return invoke_ole_clipboard(state,memory,{"internal-ole-clipboard","Render",1});
    }
    const auto clipboard_formats=[&]{auto formats=gui_.clipboard_order;for(const auto& [id,handle]:gui_.clipboard){(void)handle;if(std::find(formats.begin(),formats.end(),id)==formats.end())formats.push_back(id);}
        const bool text=gui_.clipboard_native_text || gui_.clipboard.contains(1) || gui_.clipboard.contains(13);
        if(text){if(std::find(formats.begin(),formats.end(),13)==formats.end())formats.push_back(13);if(std::find(formats.begin(),formats.end(),1)==formats.end())formats.push_back(1);}return formats;};
    if(symbol=="OleDuplicateData"){
        const auto format=static_cast<std::uint16_t>(arg(1));
        if(format==2){
            const auto bitmap=gui_.bitmaps.find(arg(0));
            if(bitmap==gui_.bitmaps.end())fail(6);
            else {sync_raster_bitmap(memory,arg(0));GuiBitmap copy{bitmap->second.width,bitmap->second.height,bitmap->second.pixels};copy.bits_per_pixel=bitmap->second.bits_per_pixel;copy.raw_alpha=bitmap->second.raw_alpha;result=gui_.next_object++;gui_.bitmaps.emplace(result,std::move(copy));}
        }else if(format==14){
            start_callbacks(state,memory,{{resolve("gdi32.dll","CopyEnhMetaFileW").value,{arg(0),0}}},Continuation::ReturnCallback);return std::nullopt;
        }else if(format==3 || format==9)fail(50);
        else {
            const auto block=gui_.global_memory.find(arg(0));const auto flags=dword(2)?dword(2):2U;
            if(flags&~0x7f72U)fail(87);
            else if(block==gui_.global_memory.end() || !block->second.address)fail(6);
            else {
                std::vector<std::uint8_t> bytes(static_cast<std::size_t>(block->second.size));memory.read(GuestAddress{block->second.address},bytes);
                result=allocate_global(bytes.size(),flags);if(!result)last_error_=8;else if(!bytes.empty())memory.write(GuestAddress{gui_.global_memory.at(result).address},bytes);
            }
        }
    }else if(symbol=="DragAcceptFiles"){
        const auto found=gui_.windows.find(arg(0));if(found==gui_.windows.end())fail(1400);else {if(arg(1))found->second.ex_style|=0x10U;else found->second.ex_style&=~0x10U;present_gui(arg(0));}
    }else if(symbol=="AttachThreadInput"){
        const auto first=thread_from_identifier(static_cast<std::uint32_t>(arg(0))),second=thread_from_identifier(static_cast<std::uint32_t>(arg(1)));
        if(first==second || !threads_.items.contains(first) || !threads_.items.contains(second))fail(87);
        else if(thread_desktop_object(first)!=thread_desktop_object(second))fail(5);
        else if(!gui_.message_threads.contains(first) || !gui_.message_threads.contains(second))fail(87);
        else {
            const auto target_cursor=threads_.input_queue(second).cursor;
            const auto key=std::make_pair(std::min(first,second),std::max(first,second));
            if(arg(2))gui_.input_attachments.emplace(key.first,key.second);
            else if(!gui_.input_attachments.erase(key)){fail(87);arg.return_to(state,0);return std::nullopt;}
            if(arg(2)){auto* current=gui_caret(first);const auto generation=current?current->generation:0;
                for(auto it=gui_.carets.begin();it!=gui_.carets.end();)if(gui_input_connected(it->first,first) && it->second.generation!=generation){draw_gui_caret(memory,it->second,false);it=gui_.carets.erase(it);}else ++it;}
            gui_.mouse_clicks.clear();
            reset_input_queue(first);
            if(!arg(2) && !gui_input_connected(first,second)){
                reset_input_queue(second);
                threads_.input_queue(first).cursor=0;
            }
            threads_.input_queue(second).cursor=target_cursor;
            present_gui_cursor();
            result=1;}
    }else if(symbol=="ClipCursor" || symbol=="GetClipCursor"){
        const auto screen=gui_virtual_screen_bounds(gui_monitors());
        try {
            if(!cursor_access(symbol=="GetClipCursor"?2U:0x10U))fail(5);
            else if(symbol=="GetClipCursor"){
                if(!arg(0))fail(87);
                else {
                    const auto rect=gui_.cursor_clip.value_or(screen);
                    memory.check(GuestAddress{arg(0)},16,Access::Write);
                    for(unsigned i=0;i<4;++i)memory.store(GuestAddress{arg(0)+i*4},32,static_cast<std::uint32_t>(rect[i]));
                    result=1;
                }
            }else{
                auto rect=screen;
                if(arg(0))for(unsigned i=0;i<4;++i)rect[i]=signed_word(memory.load(GuestAddress{arg(0)+i*4},32));
                if(rect[0]>rect[2] || rect[1]>rect[3])fail(87);
                else{
                    for(unsigned i=0;i<2;++i){rect[i]=std::max(screen[i],rect[i]);rect[i+2]=std::min(screen[i+2],rect[i+2]);}
                    if(rect[0]>rect[2] || rect[1]>rect[3])rect=screen;
                    auto point=gui_.pointer_position;
                    if(native_gui_)if(auto current=native_gui_->cursor_position())point=*current;
                    const auto clipped=gui_clip_cursor_point(point,rect);
                    if(native_gui_ && point!=clipped && !native_gui_->set_cursor_position(clipped[0],clipped[1]))fail(5);
                    else{
                        if(arg(0))gui_.cursor_clip=rect;else gui_.cursor_clip.reset();
                        gui_.pointer_position=clipped;
                        if(native_gui_ && point!=clipped)dinput_cursor_warped();
                        result=1;
                    }
                }
            }
        }catch(const MemoryFault&){fail(998);}
    }else if(symbol=="DragFinish"){
        start_callbacks(state,memory,{{resolve("kernel32.dll","GlobalFree").value,{arg(0)}}},Continuation::Return,0);return std::nullopt;
    }else if(symbol.starts_with("DragQuery")){
        const auto block=gui_.global_memory.find(arg(0));
        if(block==gui_.global_memory.end() || !block->second.address)fail(6);
        else if(block->second.size<20 || block->second.size>output_limit)fail(13);
        else {
            const auto base=block->second.address,size=block->second.size;
            if(symbol=="DragQueryPoint"){
                if(!arg(1))fail(87);else {const auto point=memory.load(GuestAddress{base+4},64);const bool client=memory.load(GuestAddress{base+12},32)==0;memory.store(GuestAddress{arg(1)},64,point);result=client?1:0;}
            }else {
                const auto offset=memory.load(GuestAddress{base},32);const bool wide=memory.load(GuestAddress{base+16},32)!=0;const unsigned unit=wide?2:1;
                if(offset<20 || offset>size || size-offset<unit*2)fail(13);
                else {
                    std::vector<std::u16string> paths;std::uint64_t at=offset;bool terminated=false;
                    while(at+unit<=size){
                        if(!memory.load(GuestAddress{base+at},wide?16:8)){terminated=!paths.empty() || (at+unit*2<=size && !memory.load(GuestAddress{base+at+unit},wide?16:8));break;}
                        std::u16string text;std::string ansi;bool ended=false;
                        while(at+unit<=size){const auto c=memory.load(GuestAddress{base+at},wide?16:8);at+=unit;if(!c){ended=true;break;}if(wide)text+=static_cast<char16_t>(c);else ansi+=static_cast<char>(c);}
                        if(!ended)break;paths.push_back(wide?std::move(text):utf8_to_utf16_lossy(ansi));
                    }
                    if(!terminated)fail(13);
                    else if(dword(1)==UINT32_MAX)result=paths.size();
                    else if(dword(1)<paths.size()){
                        auto& text=paths[dword(1)];
                        const bool selectable=symbol=="DragQueryFileAorW";
                        const bool output_wide=selectable?!dword(4):symbol.ends_with('W');
                        if(selectable && dword(5) && text.size()<260){
                            GuestScratch scratch(*this,memory,state);
                            const auto source=scratch.text(text),target=scratch.allocate(520);
                            if(source && target){
                                const auto length=nested_service(state,memory,"kernel32.dll","GetShortPathNameW",{source,target,260});
                                if(length && length<260)text=read_utf16(memory,GuestAddress{target},259);
                            }
                        }
                        const auto ansi=output_wide?std::string{}:utf16_to_ansi(text);const auto length=output_wide?text.size():ansi.size();
                        if(!arg(2))result=length;
                        else if(dword(3)){
                            result=std::min<std::size_t>(length,dword(3)-1);
                            if(output_wide)memory.write(GuestAddress{arg(2)},utf16_bytes(text.substr(0,result)));
                            else {std::vector<std::uint8_t> bytes(ansi.begin(),ansi.begin()+static_cast<std::ptrdiff_t>(result));bytes.push_back(0);memory.write(GuestAddress{arg(2)},bytes);}
                        }
                        if(selectable)result=length;
                    }
                }
            }
        }
    }else if (symbol == "GlobalAlloc") {
        // 已淘汰的 DDESHARE／DISCARDABLE 等旗標可接受；配置一律留在客體 heap。
        if (dword(0) & ~0x7f72U) fail(87);
        else { result = allocate_global(arg(1), dword(0)); if (!result) last_error_ = 8; }
    } else if (symbol == "GlobalReAlloc" || symbol == "LocalReAlloc") {
        try {
        const auto handle=arg(0),requested=arg(1);const auto flags=dword(2);
        auto found=gui_.global_memory.find(handle);
        if(found==gui_.global_memory.end() && runtime_.local_allocations.contains(handle)) {
            const auto allocation=allocations_.find(handle);
            if(allocation!=allocations_.end())found=gui_.global_memory.emplace(handle,GuiGlobalMemory{handle,allocation->second,0,0,false}).first;
        }
        if(flags&~0x7ff2U)fail(87);
        else if(found==gui_.global_memory.end())fail(6);
        else if(found->second.clipboard_owned)fail(5);
        else {
            auto& block=found->second;const bool movable=(block.flags&2)!=0;
            if(flags&0x80U) {
                // MODIFY 忽略大小。Global 可將 fixed 改為 handle；Local 保留原型態。
                if(!movable && symbol=="GlobalReAlloc" && (flags&2)) {
                    if(gui_.global_memory.size()>=65536)fail(8);
                    else {
                        auto replacement=block;replacement.flags|=flags&0x2102U;
                        const auto next=gui_.next_object;
                        gui_.global_memory.emplace(next,replacement);++gui_.next_object;
                        gui_.global_memory.erase(found);runtime_.local_allocations.erase(handle);result=next;
                    }
                } else {if(movable)block.flags|=flags&0x2100U;result=handle;}
            } else if(flags&(symbol=="LocalReAlloc"?0xf00U:0x100U))fail(87);
            else if(movable && !requested) {
                if(!(flags&2) || block.locks)fail(87);
                else {
                    if(block.address)(void)free_heap(memory,block.address,state);
                    block.address=0;block.size=0;result=handle;
                }
            } else if(requested>memory.limit())fail(8);
            else {
                const auto allocation=allocations_.find(block.address);
                const auto capacity=allocation==allocations_.end()?0:allocation->second;
                if(block.address && requested<=capacity) {
                    if((flags&0x40U) && requested>block.size) {
                        std::vector<std::uint8_t> zeros(static_cast<std::size_t>(requested-block.size));
                        memory.write(GuestAddress{block.address+block.size},zeros);
                    }
                    block.size=requested;result=handle;
                } else if((!movable || block.locks) && !(flags&2))fail(8);
                else {
                    const auto keep=static_cast<std::size_t>(std::min(block.size,requested));
                    std::vector<std::uint8_t> bytes(keep);
                    if(keep)memory.read(GuestAddress{block.address},bytes);
                    const auto address=allocate_heap(memory,requested);
                    if(!address)fail(8);
                    else {
                        try {
                            if(keep)memory.write(GuestAddress{address},bytes);
                            auto replacement=block;replacement.address=address;replacement.size=requested;
                            if(!movable)gui_.global_memory.emplace(address,replacement);
                            const bool local=runtime_.local_allocations.contains(block.address);
                            if(local && !movable)runtime_.local_allocations.insert(address);
                            if(block.address)(void)free_heap(memory,block.address,state);
                            if(local)runtime_.local_allocations.erase(block.address);
                            if(movable){block.address=address;block.size=requested;result=handle;}
                            else {gui_.global_memory.erase(found);result=address;}
                        } catch(...) {
                            if(!movable)gui_.global_memory.erase(address);
                            runtime_.local_allocations.erase(address);
                            (void)free_heap(memory,address,state);throw;
                        }
                    }
                }
            }
        }
        } catch(const std::bad_alloc&) { fail(8); }
    } else if (symbol == "GlobalHandle") {
        for (const auto& [handle, block] : gui_.global_memory)
            if (block.address == arg(0) && block.address) { result = handle; break; }
        if (!result) last_error_ = 6;
    } else if (symbol == "GlobalFree" || symbol == "GlobalLock" || symbol == "GlobalUnlock" ||
               symbol == "GlobalSize" || symbol == "GlobalFlags") {
        const auto found = gui_.global_memory.find(arg(0));
        if (symbol == "GlobalFree" && !arg(0)) result = 0;
        else if (found == gui_.global_memory.end()) {
            fail(6);
            if (symbol == "GlobalFree") result = arg(0);
            else if (symbol == "GlobalFlags") result = 0x8000;
        } else {
            auto& block = found->second;
            if (symbol == "GlobalSize") result = block.size;
            else if (symbol == "GlobalFlags") result = std::min(block.locks, 255U) | ((block.flags&2)?block.flags&0x2100U:0U) | ((block.flags & 2) && !block.address ? 0x4000U : 0U);
            else if (symbol == "GlobalLock") {
                if (!block.address) fail(157);
                else if ((block.flags & 2) && block.locks == UINT32_MAX) fail(8);
                else { if (block.flags & 2) ++block.locks; result = block.address; }
            } else if (symbol == "GlobalUnlock") {
                if (!(block.flags & 2)) result = 1;
                else if (!block.locks) fail(158);
                else { --block.locks; result = block.locks ? 1 : 0; if (!block.locks) last_error_ = 0; }
            } else {
                if (block.clipboard_owned) { last_error_ = 5; result = arg(0); }
                else if (block.address && !free_heap(memory, block.address, state)) { last_error_ = 6; result = arg(0); }
                else { runtime_.local_allocations.erase(block.address);gui_.global_memory.erase(found); result = 0; }
            }
        }
    } else if(symbol=="GetClipboardViewer" || symbol=="SetClipboardViewer" || symbol=="ChangeClipboardChain"){
        if(symbol=="GetClipboardViewer")result=clipboard_notice(ClipboardNoticeAction::Viewer).state.viewer;
        else if(symbol=="SetClipboardViewer" && !arg(0)){
            result=clipboard_notice(ClipboardNoticeAction::AddViewer,0).previous;
            gui_.clipboard_viewers.clear();
        }else {
            const auto target=shared_gui_window(arg(0),false);
            const auto valid=[&](std::uint64_t hwnd){return gui_.windows.contains(hwnd) || shared_gui_window(hwnd,false).has_value();};
            if(!arg(0) || (!gui_.windows.contains(arg(0)) && !target))fail(1400);
            else if(target && !allowed_gui_window(*target))fail(5);
            else if(const auto local=gui_.windows.find(arg(0));local!=gui_.windows.end() && gui_.user_objects.at(local->second.desktop_object).station!=gui_.user_handles.at(gui_.station_handle).object)fail(5);
            else if(symbol=="SetClipboardViewer"){
                const auto update=clipboard_notice(ClipboardNoticeAction::AddViewer,arg(0));
                gui_.clipboard_viewers.insert(arg(0));
                start_callbacks(state,memory,{{resolve("user32.dll","SendMessageW").value,{arg(0),0x308,gui_.clipboard_owner,0}}},Continuation::Return,update.previous);return std::nullopt;
            }else if(arg(1) && !valid(arg(1)))fail(1400);
            else if(arg(0)==arg(1))fail(87);
            else {
                const auto update=clipboard_notice(ClipboardNoticeAction::RemoveViewer,arg(0),arg(1));gui_.clipboard_viewers.erase(arg(0));
                if(update.forward){start_callbacks(state,memory,{{resolve("user32.dll","SendMessageW").value,{update.forward,0x30d,arg(0),arg(1)}}},Continuation::ReturnCallback);return std::nullopt;}
                result=1;
            }
        }
    } else if(symbol=="GetClipboardSequenceNumber")result=gui_.clipboard_sequence;
    else if(symbol=="GetOpenClipboardWindow")result=clipboard_notice(ClipboardNoticeAction::Viewer).state.open_window;
    else if(symbol=="AddClipboardFormatListener" || symbol=="RemoveClipboardFormatListener"){
        const auto window=gui_.windows.find(arg(0));
        if(window==gui_.windows.end())fail(1400);
        else if(gui_.user_objects.at(window->second.desktop_object).station!=gui_.user_handles.at(gui_.station_handle).object)fail(5);
        else if(symbol=="AddClipboardFormatListener") {if(!gui_.clipboard_listeners.insert(arg(0)).second)fail(87);else result=1;}
        else if(!gui_.clipboard_listeners.erase(arg(0)))fail(87);else result=1;
    }else if(symbol=="CountClipboardFormats" || symbol=="EnumClipboardFormats" || symbol=="GetUpdatedClipboardFormats" || symbol=="GetPriorityClipboardFormat"){
        const auto formats=clipboard_formats();
        if(symbol=="CountClipboardFormats")result=formats.size();
        else if(symbol=="EnumClipboardFormats"){
            if(gui_.clipboard_open_thread!=threads_.current)fail(1418);
            else{
                auto next=formats.begin();
                if(dword(0)){
                    next=std::find(next,formats.end(),dword(0));
                    if(next!=formats.end())++next;
                }
                result=next==formats.end()?0:*next;last_error_=0;
            }
        }else if(symbol=="GetUpdatedClipboardFormats"){
            try{
                memory.store(GuestAddress{arg(2)},32,formats.size());
                if(!formats.empty() && !arg(0))fail(998);
                else if(dword(1)<formats.size())fail(122);
                else{
                    if(!formats.empty())memory.check(GuestAddress{arg(0)},formats.size()*4,Access::Write);
                    for(std::size_t i=0;i<formats.size();++i)memory.store(GuestAddress{arg(0)+4*i},32,formats[i]);
                    result=1;
                }
            }catch(const MemoryFault&){fail(998);}
        }else if(!formats.empty()){
            result=UINT32_MAX;
            try{
                const auto count=signed_word(arg(1));
                for(std::int32_t i=0;i<count;++i){
                    const auto format=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(0)+sizeof(std::uint32_t)*static_cast<std::size_t>(i)},32));
                    if(std::find(formats.begin(),formats.end(),format)!=formats.end()){result=format;break;}
                }
            }catch(const MemoryFault&){last_error_=998;}
        }
    }else if(symbol.starts_with("GetClipboardFormatName") || symbol=="NtUserGetClipboardFormatName" || symbol=="NtUserGetAtomName"){
        const bool descriptor=symbol=="NtUserGetAtomName";
        const bool native=descriptor || symbol=="NtUserGetClipboardFormatName";
        const bool ansi=symbol.ends_with('A');
        const auto atom=native?static_cast<std::uint16_t>(dword(0)):dword(0);
        std::u16string integral;
        std::u16string_view name;
        if(native && atom && atom<0xc000){
            integral=u"#"+utf8_to_utf16(std::to_string(atom));name=integral;
        }else if(atom>=0xc000 && atom<=0xffff){
            const auto id=gui_station_atom({},atom);
            if(id)name=gui_.clipboard_format_names.at(id);
            else fail(6);
        }else if(native)fail(87);
        if(!name.empty()){
            auto output=arg(1);
            auto capacity=descriptor?0U:dword(2);
            if(descriptor){
                if(!output){fail(87);arg.return_to(state,0);return {};}
                capacity=static_cast<std::uint32_t>(memory.load(GuestAddress{output+2},16));
                output=memory.load(GuestAddress{output+(x86_?4:8)},x86_?32:64);
            }
            if(native)capacity=static_cast<std::uint16_t>(capacity)/2;
            if(!capacity || (!native && signed_word(capacity)<=0))fail(ansi?234:122);
            else if(!output)fail(87);
            else if(ansi){
                const auto text=utf16_to_utf8_lossy(name);
                result=std::min<std::size_t>(text.size(),capacity-1);
                while(result && result<text.size() && (static_cast<unsigned char>(text[result])&0xc0U)==0x80U)--result;
                memory.write(GuestAddress{output},{reinterpret_cast<const std::uint8_t*>(text.data()),static_cast<std::size_t>(result)});
                memory.store(GuestAddress{output+result},8,0);
            }else{
                result=std::min<std::size_t>(name.size(),capacity-1);
                memory.write(GuestAddress{output},utf16_bytes(name.substr(0,result)));
            }
        }
    } else if (open_clipboard) {
        const auto local=gui_.windows.find(arg(0));
        const auto remote=arg(0) && local==gui_.windows.end()?shared_gui_window(arg(0),false):std::nullopt;
        if(arg(0) && local==gui_.windows.end() && !remote)fail(1400);
        else if(remote && !allowed_gui_window(*remote))fail(5);
        else if(local!=gui_.windows.end() && gui_.user_objects.at(local->second.desktop_object).station!=gui_.user_handles.at(gui_.station_handle).object)fail(5);
        else if(const auto opened=clipboard_notice(ClipboardNoticeAction::Open,arg(0));opened.error)fail(opened.error);
        else {
            if (!(ui_limits&2U) && native_gui_ && interactive_station()) {
                const auto text = native_gui_->clipboard_text();
                if (text != gui_.clipboard_native_text) {
                    release_clipboard(); gui_.clipboard_owner = 0; gui_.clipboard_native_text = text;
                }
            }
            gui_.clipboard_open_thread = threads_.current;
            gui_.clipboard_open_window = arg(0);gui_.clipboard_dirty=opened.state.pending_publication;result = 1;
        }
    } else if (symbol == "CloseClipboard") {
        if (gui_.clipboard_open_thread != threads_.current) fail(1418);
        else if(const auto closed=clipboard_notice(ClipboardNoticeAction::Close);closed.error)fail(closed.error);
        else { gui_.clipboard_open_thread = gui_.clipboard_open_window = 0;if(closed.notify)notify_clipboard(&closed); result = 1; }
    } else if (symbol == "EmptyClipboard") {
        if (gui_.clipboard_open_thread != threads_.current) fail(1418);
        else if (native_gui_ && interactive_station() && !native_gui_->clear_clipboard()) fail(5);
        else {
            const auto previous_owner=gui_.clipboard_notices.owner_window;
            release_clipboard(); gui_.clipboard_owner = gui_.clipboard_open_window;
            gui_.clipboard_native_text.reset();refresh_clipboard(true); result = 1;
            if(previous_owner){
                start_callbacks(state,memory,{{resolve("user32.dll","SendMessageW").value,{previous_owner,0x307,0,0}}},Continuation::Return,1);return std::nullopt;
            }
        }
    } else if (symbol == "GetClipboardOwner") result = gui_.clipboard_notices.owner_window;
    else if (symbol.starts_with("RegisterClipboardFormat") || symbol.starts_with("RegisterWindowMessage") || symbol=="NtUserRegisterWindowMessage") {
        if(!arg(0))fail(87);
        else if(symbol=="NtUserRegisterWindowMessage"){
            const auto address=memory.load(GuestAddress{arg(0)+(x86_?4:8)},x86_?32:64);
            const auto length=memory.load(GuestAddress{arg(0)},16)/2;
            if(address<=0xffff){if(address && address<0xc000)result=address;else fail(87);}
            else {
                std::u16string name(length,0);
                if(length)memory.read(GuestAddress{address},{reinterpret_cast<std::uint8_t*>(name.data()),length*2});
                result=gui_registered_message(name);
            }
        }else{
            const auto name=symbol.ends_with('W')?read_utf16(memory,GuestAddress{arg(0)}):ansi_to_utf16_lossy(read_ansi(memory,arg(0)));
            result=gui_registered_message(name);
        }
    } else if (symbol == "SetClipboardData") {
        const auto format=dword(0),type=(format==2 || format==9)?16U:format==14?64U:1U;
        const bool private_format=format>=0x200 && format<=0x2ff;
        const auto found = gui_.global_memory.find(arg(1));
        const bool rendering=std::any_of(gui_.clipboard_operations.begin(),gui_.clipboard_operations.end(),[&](const auto& p){const auto& op=p.second;
            return op.kind==GuiClipboardOperation::Kind::Render && !op.source && op.source_thread==threads_.current && op.window==gui_.clipboard_owner && op.type==format;});
        if (gui_.clipboard_open_thread != threads_.current && !rendering) fail(1418);
        else if (!gui_.clipboard_owner) fail(5);
        else if (!format || format>0xffff) fail(87);
        else if (arg(1) && !private_format && ((type==16 && !(format==9?gui_.palettes.contains(arg(1)):gui_.bitmaps.contains(arg(1)))) || (type==64 && !gui_.metafiles.contains(arg(1))) || (type==1 && (found==gui_.global_memory.end() || !(found->second.flags&2))))) fail(6);
        else {
            std::optional<std::u16string> text;
            if (arg(1) && (format==1 || format==13)) text=global_text(arg(1),format);
            if (arg(1) && (format==1 || format==13) && !text) fail(87);
            else if (text && native_gui_ && interactive_station() && !native_gui_->set_clipboard_text(*text)) fail(5);
            else {
                const auto old = gui_.clipboard.find(format);
                if (old != gui_.clipboard.end() && old->second != arg(1)) {
                    const auto previous = old->second;
                    const auto old_type=gui_.clipboard_types.contains(format)?gui_.clipboard_types.at(format):1U;
                    gui_.clipboard.erase(old);
                    const bool retained = std::any_of(gui_.clipboard.begin(), gui_.clipboard.end(), [&](const auto& item) { return item.second == previous; });
                    const auto block = gui_.global_memory.find(previous);
                    if (!retained && !private_format) {
                        if(old_type==16){gui_.bitmaps.erase(previous);gui_.palettes.erase(previous);rasters_.erase(previous);}
                        else if(old_type==64)gui_.metafiles.erase(previous);
                        else if(block!=gui_.global_memory.end()){if(block->second.address)(void)free_heap(memory,block->second.address,state);gui_.global_memory.erase(block);}
                    }
                }
                if(found!=gui_.global_memory.end() && !private_format)found->second.clipboard_owned=true;
                gui_.clipboard[format]=arg(1);gui_.clipboard_types[format]=type;if(std::find(gui_.clipboard_order.begin(),gui_.clipboard_order.end(),format)==gui_.clipboard_order.end())gui_.clipboard_order.push_back(format);
                std::erase_if(gui_.clipboard_ole_entries,[&](const auto& entry){return entry.format.format==format;});
                if (text) gui_.clipboard_native_text = text;
                refresh_clipboard(true);result = arg(1);
            }
        }
    } else if(symbol=="IsClipboardFormatAvailable"){
        const auto format=dword(0);
        result=gui_.clipboard.contains(format) || ((format==1 || format==13) &&
               (gui_.clipboard_native_text || gui_.clipboard.contains(format==1?13:1)));
    } else if (symbol == "GetClipboardData") {
        if (gui_.clipboard_open_thread != threads_.current) fail(1418);
        else if (const auto found = gui_.clipboard.find(dword(0)); found != gui_.clipboard.end()) result = found->second;
        else if (dword(0) == 1 || dword(0) == 13) {
            std::optional<std::u16string> text;
            const auto other = gui_.clipboard.find(dword(0) == 13 ? 1 : 13);
            if (other != gui_.clipboard.end()) text = global_text(other->second, other->first);
            else text = native_gui_ && interactive_station() ? native_gui_->clipboard_text() : gui_.clipboard_native_text;
            if (text) { result = cache_text(dword(0), *text); if (!result) last_error_ = 8; }
        }
    } else if(symbol=="TrackMouseEvent" || symbol=="_TrackMouseEvent"){
        const unsigned size=x86_?16U:24U,hover_offset=x86_?12U:16U;const std::uint8_t bits=x86_?32:64;
        if(!arg(0))fail(87);
        else try{
            if(memory.load(GuestAddress{arg(0)},32)!=size)fail(87);
            else {memory.check(GuestAddress{arg(0)},size,Access::Read);const auto flags=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(0)+4},32));const auto handle=memory.load(GuestAddress{arg(0)+8},bits);
                if(flags&0x40000000U){memory.check(GuestAddress{arg(0)},size,Access::Write);const auto found=gui_.mouse_tracking.find(threads_.current);const auto track=found==gui_.mouse_tracking.end()?GuiMouseTracking{}:found->second;memory.store(GuestAddress{arg(0)+4},32,track.flags);memory.store(GuestAddress{arg(0)+8},bits,track.window);memory.store(GuestAddress{arg(0)+hover_offset},32,track.hover_time);result=1;}
                else if(flags&~0x80000013U)fail(87);
                else if(!gui_.windows.contains(handle))fail(1400);
                else if(flags&0x80000000U){
                    const auto found=gui_.mouse_tracking.find(gui_.windows.at(handle).thread);
                    if(found!=gui_.mouse_tracking.end() && found->second.window==handle){
                        found->second.flags&=~(flags&0x13U);
                        if(!(found->second.flags&3))gui_.mouse_tracking.erase(found);
                    }
                    result=1;
                }else if(!(flags&3))result=1;
                else {
                    const auto owner=gui_.windows.at(handle).thread;
                    pump_mouse_tracking();
                    if(native_gui_)if(const auto point=native_gui_->cursor_position())gui_.pointer_position=*point;
                    const auto point=gui_.pointer_position;
                    const auto hit=gui_mouse_hit(gui_,point[0],point[1],gui_.input_desktop);
                    const bool inside=hit.first==handle && ((hit.second!=1)==bool(flags&16));
                    if(!inside && (flags&2)){
                        GuiMessage leave{handle,0,0,(flags&16)?0x2a2U:0x2a3U};
                        leave.thread=owner;leave.queue_priority=1;enqueue_gui_message(std::move(leave));
                    }else if(inside){
                        const auto requested=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(0)+hover_offset},32));
                        const auto time=(flags&1) && requested && requested!=UINT32_MAX?requested:gui_.mouse_hover_time;
                        gui_.mouse_tracking[owner]={handle,runtime_.clock_ticks+std::uint64_t{time}*10000,flags,time,point};
                    }else gui_.mouse_tracking.erase(owner);
                    result=1;
                }
            }
        }catch(const MemoryFault&){fail(998);}
    } else if(symbol=="GetAsyncKeyState"){
        const auto key=dword(0);
        if(key<256 && interactive_station() && gui_.input_desktop==thread_desktop_object(threads_.current)){
            pump_gui(memory,false);auto& value=gui_.async_keyboard[key];
            if(native_gui_ && !gui_.injected_keys[key])if(const auto down=native_gui_->physical_key_state(key)){if(*down && !(value&0x80))value|=1;value=static_cast<std::uint8_t>((value&1U)|(*down?0x80U:0));}
            result=((value&0x80)?0x8000U:0U)|(value&1U);value&=0x80;
        }
    } else if(symbol=="GetLastInputInfo"){
        if(!arg(0))fail(87);
        else try{
            if(memory.load(GuestAddress{arg(0)},32)!=8)fail(87);
            else {memory.check(GuestAddress{arg(0)},8,Access::Write);pump_gui(memory,false);auto tick=gui_.last_input_ticks/10000;
                if(native_gui_ && interactive_station())if(const auto idle=native_gui_->input_idle_milliseconds()){const auto now=runtime_.clock_ticks/10000;tick=std::max(tick,now-std::min(now,*idle));}
                memory.store(GuestAddress{arg(0)+4},32,static_cast<std::uint32_t>(tick));result=1;}
        }catch(const MemoryFault&){fail(998);}
    } else if(symbol=="SetCursorPos" || symbol=="SetPhysicalCursorPos"){ // 虛擬桌面固定 96 DPI，實體座標與邏輯座標相同。
        if(!cursor_access(0x10))fail(5);
        else {
            const auto rect=gui_.cursor_clip?*gui_.cursor_clip:gui_virtual_screen_bounds(gui_monitors());
            const auto point=gui_clip_cursor_point({signed_word(arg(0)),signed_word(arg(1))},rect);
            const auto before=gui_.pointer_position;
            if(native_gui_ && !native_gui_->set_cursor_position(point[0],point[1]))fail(5);
            else{gui_.pointer_position=point;record_mouse_move_point(point[0],point[1],static_cast<std::uint32_t>(runtime_.clock_ticks/10000),0);if(native_gui_)dinput_cursor_warped();
                if(point!=before)post_cursor_move(point,static_cast<std::uint32_t>(runtime_.clock_ticks/10000));result=1;}
        }
    } else if(symbol=="GetCursorInfo" || symbol=="NtUserGetCursorInfo"){
        const bool native=symbol=="NtUserGetCursorInfo";
        const unsigned size=x86_?20:24,point=x86_?12:16;
        if(!arg(0)){if(!native)fail(87);}
        else if(!native && memory.load(GuestAddress{arg(0)},32)!=size)fail(87);
        else {memory.check(GuestAddress{arg(0)},size,Access::Write);if(native_gui_)if(const auto position=native_gui_->cursor_position())gui_.pointer_position=*position;
            detail::cursor_refresh_stamp().store(detail::cursor_steady_ns(),std::memory_order_release);
            memory.store(GuestAddress{arg(0)+4},32,(native || gui_.cursor) && gui_.cursor_count>=0?1:0);memory.store(GuestAddress{arg(0)+8},x86_?32:64,gui_.cursor);
            memory.store(GuestAddress{arg(0)+point},32,static_cast<std::uint32_t>(gui_.pointer_position[0]));memory.store(GuestAddress{arg(0)+point+4},32,static_cast<std::uint32_t>(gui_.pointer_position[1]));result=1;}
    } else if (symbol == "GetCursorPos" || symbol == "GetPhysicalCursorPos") {
        if(!cursor_access(2))fail(5);
        else if(!arg(0))fail(87);
        else try{
            memory.check(GuestAddress{arg(0)},8,Access::Write);
            if(native_gui_)if(const auto position=native_gui_->cursor_position())gui_.pointer_position=*position;
            if(gui_.cursor_clip)gui_.pointer_position=gui_clip_cursor_point(gui_.pointer_position,*gui_.cursor_clip);
            for(unsigned i=0;i<2;++i)memory.store(GuestAddress{arg(0)+4*i},32,static_cast<std::uint32_t>(gui_.pointer_position[i]));
            result=1;
        }catch(const MemoryFault&){fail(998);}
    } else if (symbol == "GlobalMemoryStatus" || symbol == "GlobalMemoryStatusEx") {
        const bool extended = symbol.ends_with("Ex");
        if (!arg(0) || (extended && memory.load(GuestAddress{arg(0)}, 32) != 64)) fail(87);
        else {
            try{
                std::array<std::uint64_t,6> values{};const auto error=memory_status_fields(memory,values);
                if(error)fail(error);else{
                    const unsigned unit=extended || !x86_?8:4,size=extended?64:8+6*unit;
                    memory.check(GuestAddress{arg(0)},size,Access::Write);memory.write(GuestAddress{arg(0)},std::vector<std::uint8_t>(size));
                    memory.store(GuestAddress{arg(0)},32,size);memory.store(GuestAddress{arg(0)+4},32,(values[0]-values[1])*100/values[0]);
                    for(unsigned i=0;i<values.size();++i){auto value=values[i];
                        if(unit==4){value=std::min<std::uint64_t>(value,UINT32_MAX);
                            if(i<2 && !runtime_.image.large_address_aware && value>UINT64_C(0x80000000) && value<UINT32_MAX)value=UINT64_C(0x80000000);}
                        memory.store(GuestAddress{arg(0)+8+i*unit},static_cast<std::uint8_t>(unit*8),value);
                    }
                    result=extended?1:0;
                }
            }catch(const MemoryFault&){fail(998);}catch(const std::bad_alloc&){fail(8);}
        }
    } else if (symbol == "GetThreadTimes" || symbol == "GetProcessTimes" || symbol == "QueryProcessCycleTime") {
        const bool cycles = symbol == "QueryProcessCycleTime",process = symbol != "GetThreadTimes";
        const auto tid = process ? 0 : thread_id(arg(0));
        const bool known=process?process_object_type(arg(0))==u"Process":tid!=0;
        const bool allowed=process?(process_handle_pid(arg(0),0x400)!=0 || process_handle_pid(arg(0),0x1000)!=0):(thread_access(arg(0))&0x840U)!=0;
        if(!known)fail(6);
        else if(!allowed)fail(5);

        else if (!arg(1) || (!cycles && (!arg(2) || !arg(3) || !arg(4)))) fail(87);
        else if(process){
            std::array<std::uint64_t,5> values{};const auto error=query_process_accounting(memory,arg(0),values,cycles);
            if(error)fail(error);else if(cycles){memory.store(GuestAddress{arg(1)},64,values[4]);result=1;}
            else {for(unsigned i=1;i<=4;++i)memory.check(GuestAddress{arg(i)},8,Access::Write);for(unsigned i=0;i<4;++i)memory.store(GuestAddress{arg(i+1)},64,values[i]);result=1;}
        }
        else if(cycles){
            std::uint64_t total=0;for(const auto& [id,thread]:threads_.items){(void)id;total+=thread.cycles;}
            memory.store(GuestAddress{arg(1)},64,total);result=1;
        }
        else if(runtime_.host_clock && !process)fail(50); // 尚未按客體執行緒分攤宿主 CPU 時間。
        else {
            const auto cpu=runtime_.host_clock?host_process_cpu_time():std::optional<ProcessCpuTime>{ProcessCpuTime{runtime_.clock_ticks,0}};
            if(!cpu){fail(50);arg.return_to(state,result);return std::nullopt;}
            for (unsigned i = 1; i <= 4; ++i) memory.check(GuestAddress{arg(i)}, 8, Access::Write);
            const bool exited = !process && threads_.items.contains(tid) && threads_.items.at(tid).status == ThreadStatus::Exited;
            memory.store(GuestAddress{arg(1)}, 64, runtime_.process_creation_time);
            memory.store(GuestAddress{arg(2)}, 64, exited ? runtime_.system_filetime() : 0);
            memory.store(GuestAddress{arg(3)}, 64, cpu->kernel-(runtime_.host_clock?runtime_.process_start_kernel:0));
            memory.store(GuestAddress{arg(4)}, 64, cpu->user-(runtime_.host_clock?runtime_.process_start_user:0));result=1;
        }
    } else if (symbol == "MessageBeep") {
        if (native_gui_) native_gui_->beep(); result = 1;
    } else if (symbol == "MakeDragList") {
        const auto found = gui_.windows.find(arg(0));
        if (found == gui_.windows.end()) fail(1400);
        else if (found->second.class_name != u"listbox" || (found->second.style & (2U | 8U | 0x800U))) fail(87);
        else { gui_.drag_lists.insert(arg(0)); result = 1; }
    } else if (symbol == "LBItemFromPt") {
        result = UINT64_MAX;
        const auto found = gui_.windows.find(arg(0));
        if (found != gui_.windows.end() && gui_control_class(found->second) == u"listbox") {
            auto& window = found->second;
            auto x = static_cast<std::int64_t>(signed_word(arg(1))), y = static_cast<std::int64_t>(signed_word(arg(1) >> 32));
            const auto origin=gui_client_origin(gui_,arg(0));x-=origin[0];y-=origin[1];
            if(x>=0 && x<window.width){
                const auto top=listbox_top(native_gui_.get(),arg(0),window);
                if(y>=0 && y<window.height){
                    auto row=static_cast<std::int64_t>(listbox_row_at_y(window,top,static_cast<std::uint32_t>(y)));
                    if(native_gui_)if(const auto hit=native_gui_->list_hit_test(arg(0),static_cast<std::int32_t>(x),static_cast<std::int32_t>(y)))row=(*hit)[0];
                    if(row>=0 && static_cast<std::uint64_t>(row)<window.items.size())result=static_cast<std::uint64_t>(row);
                }else if(arg(2) && !window.items.empty()){
                    const auto now=static_cast<std::uint32_t>(runtime_.clock_ticks/10000);
                    if(!window.list_drag_scrolled || now-window.list_drag_scroll_time>=50){
                        const auto next=y<0?(top?top-1:0):std::min(top+1,static_cast<std::uint32_t>(window.items.size()-1));
                        listbox_set_top(native_gui_.get(),arg(0),window,next);
                        window.list_drag_scrolled=true;window.list_drag_scroll_time=now;
                    }
                }
            }
        } else last_error_ = 1400;
    } else if (symbol == "DrawInsert") {
        const auto found = gui_.windows.find(arg(1));
        if (found == gui_.windows.end() || found->second.parent != arg(0) || !gui_.drag_lists.contains(arg(1))) last_error_ = 1400;
        else draw_drag_insertion(memory,arg(0),arg(1),signed_word(arg(2)));
    } else throw HostCallFault("尚未實作 GUI 延伸服務：" + std::string(symbol));
    arg.return_to(state, result);
    return std::nullopt;
}
}
