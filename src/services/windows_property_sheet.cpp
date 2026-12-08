#include "ansi_codepage.hpp"
#include "x64arm/windows_services.hpp"
#include "x64arm/windows_window_state.hpp"
#include "x64arm/windows_geometry.hpp"
#include "x64arm/unicode.hpp"
#include <algorithm>

namespace x64arm {
namespace {
// sheet.phase：等待中的回呼結果。
constexpr std::uint32_t page_create=1,page_activate=2,page_kill=3,page_apply=4,page_query_cancel=5,page_reset=6,page_help=7,page_precreate=8,
    page_wizard=9,page_place=10,page_finish=11,sheet_layout=12,sheet_initialized=13,sheet_precreate=14,page_remove=15,page_siblings=16;
// sheet.action：由訊息啟動、可能跨越多次回呼的流程。
constexpr std::uint32_t act_select=0,act_ok=1,act_cancel=2,act_apply=3,act_help=4,act_back=5,act_next=6,act_finish=7,
    act_tab_changing=8,act_tab_change=9,act_init=10,act_remove=11,act_siblings=12,act_add=13,act_key=14;
constexpr std::size_t no_page=SIZE_MAX;
// 與 comctl32 相同的控制項 ID；呼叫端（例如 MFC）以 GetDlgItem 直接調整分頁與按鈕。
constexpr std::uint32_t id_tab=0x3020,id_apply=0x3021,id_back=0x3023,id_next=0x3024,id_finish=0x3025,id_line=0x3026,id_header_line=0x3027,
    id_header_title=0x3028,id_header_subtitle=0x3029;
constexpr std::uint32_t psh_proptitle=1,psh_propsheetpage=8,psh_wizardhasfinish=0x10,psh_usepstartpage=0x40,psh_noapplynow=0x80,psh_usecallback=0x100,
    psh_hashelp=0x200,psh_modeless=0x400,psh_wizardcontexthelp=0x1000,psh_header=0x80000,psh_nocontexthelp=0x2000000,psh_resizable=0x4000000;
constexpr std::uint32_t psp_hashelp=0x20,psp_premature=0x400,psp_hideheader=0x800;
constexpr std::int32_t margin=7,pad=4,button_width=75,button_height=23,button_gap=6,header_height=58;
// PSH_WIZARD、PSH_WIZARD97（新舊兩種值）、PSH_WIZARD_LITE、PSH_AEROWIZARD 都採精靈流程。
bool wizard(std::uint32_t flags){return (flags&0x01406020U)!=0;}
bool wizard_header(std::uint32_t flags){return (flags&0x01006000U)!=0 && (flags&psh_header)!=0;}
}

std::u16string WindowsServices::property_sheet_text(GuestMemory& memory,std::uint64_t instance,std::uint64_t text,bool wide){
    if(!text)return {};
    if(text>=65536)return wide?read_utf16(memory,GuestAddress{text}):ansi_to_utf16_lossy(read_ansi(memory,text));
    // 字串資源 16 筆一組，每筆以 WCHAR 個數開頭。
    const auto entry=gui_resource(memory,instance,(text>>4)+1,6,wide);if(!entry)return {};
    const auto image=resource_image(entry,true);if(!image)return {};
    auto at=image->base+memory.load(GuestAddress{entry},32);const auto end=at+memory.load(GuestAddress{entry+4},32);
    for(std::uint64_t i=0;i<16 && at+2<=end;++i){
        const auto length=memory.load(GuestAddress{at},16);at+=2;if(length*2>end-at)return {};
        if(i==(text&15)){std::u16string result;result.reserve(static_cast<std::size_t>(length));for(std::uint64_t n=0;n<length;++n)result.push_back(static_cast<char16_t>(memory.load(GuestAddress{at+n*2},16)));return result;}
        at+=length*2;
    }
    return {};
}
void WindowsServices::discard_property_sheet(GuestMemory& memory,const GuestState& state,std::uint64_t handle){
    const auto found=gui_.property_sheets.find(handle);if(found==gui_.property_sheets.end())return;
    auto sheet=std::move(found->second);gui_.property_sheets.erase(found);
    // 呼叫端建立的頁面還給呼叫端；屬性表自行建立而尚未銷毀的頁面在此回收。
    for(const auto& page:sheet.pages){
        const auto entry=gui_.property_pages.find(page.handle);if(entry==gui_.property_pages.end())continue;
        if(!entry->second.sheet_owned){entry->second.used=false;continue;}
        if(const auto ref=entry->second.ref_parent){const auto value=memory.load(GuestAddress{ref},32);if(value)memory.store(GuestAddress{ref},32,value-1);}
        (void)free_heap(memory,entry->second.descriptor,state);gui_.property_pages.erase(entry);
    }
    release_gui_scratch(memory,state,sheet.scratch);
}
std::array<std::int32_t,4> WindowsServices::property_page_rect(std::uint64_t handle,std::size_t index){
    const auto& sheet=gui_.property_sheets.at(handle);const auto& root=gui_.windows.at(handle);const auto& page=sheet.pages.at(index);
    const auto width=static_cast<std::int32_t>(root.width),height=static_cast<std::int32_t>(root.height);
    if(wizard(sheet.flags)){
        // 精靈內頁在標題區下方；PSP_HIDEHEADER 的外頁覆蓋分隔線以上的整個區域。
        const auto line=gui_child(handle,id_line);
        const std::int32_t line_y=line?gui_.windows.at(line).y:height-button_height-margin-11;
        if(wizard_header(sheet.flags) && (page.flags&psp_hideheader))return {0,0,width,std::max(0,line_y)};
        const std::int32_t top=wizard_header(sheet.flags)?header_height+1+margin:margin;
        return {margin,top,std::max(0,width-2*margin),std::max(0,line_y-margin-top)};
    }
    const auto tab=gui_.windows.find(sheet.tab);
    if(tab==gui_.windows.end())return {margin,margin,static_cast<std::int32_t>(sheet.width),static_cast<std::int32_t>(sheet.height)};
    layout_gui_tab(tab->second);const auto& d=tab->second.tab->display;
    return {tab->second.x+d[0]+pad,tab->second.y+d[1]+pad,std::max(0,d[2]-d[0]-2*pad),std::max(0,d[3]-d[1]-2*pad)};
}
void WindowsServices::set_property_sheet_button(std::uint64_t handle,std::uint32_t id,std::optional<bool> visible,std::optional<bool> enabled,const std::u16string* text){
    const auto button=gui_child(handle,id);if(!button)return;auto& window=gui_.windows.at(button);
    if(visible){if(*visible)window.style|=0x10000000U;else window.style&=~0x10000000U;window.visible=*visible;if(native_gui_)show_native_window(button,*visible,false);}
    if(enabled)gui_set_window_enabled(window,*enabled);
    if(text)window.title=*text;
    present_gui(button);
}
void WindowsServices::update_property_wizard_buttons(std::uint64_t handle){
    auto& sheet=gui_.property_sheets.at(handle);const auto flags=sheet.wizard_buttons;
    // PSWIZB_FINISH／PSWIZB_DISABLEDFINISH 在沒有 PSH_WIZARDHASFINISH 時以「完成」取代「下一步」。
    const bool has_finish=(sheet.flags&psh_wizardhasfinish)!=0,show_finish=has_finish || (flags&12U)!=0;
    set_property_sheet_button(handle,id_back,std::nullopt,(flags&1U)!=0);
    set_property_sheet_button(handle,id_next,has_finish || !show_finish,(flags&2U)!=0);
    set_property_sheet_button(handle,id_finish,show_finish,(flags&4U)!=0);
    const std::uint32_t preferred=show_finish && (flags&4U)?id_finish:(flags&2U) && (has_finish || !show_finish)?id_next:(flags&1U)?id_back:2U;
    gui_.windows.at(handle).default_id=preferred;
    for(const auto id:{id_back,id_next,id_finish,2U})if(const auto button=gui_child(handle,id)){
        auto& window=gui_.windows.at(button);if((window.style&15U)>1U)continue;
        window.style=(window.style&~15U)|(id==preferred?1U:0U);present_gui(button);
    }
}
void WindowsServices::select_property_page(std::uint64_t handle,std::size_t index){
    auto& sheet=gui_.property_sheets.at(handle);sheet.selected=index;
    for(std::size_t i=0;i<sheet.pages.size();++i){
        const auto window=sheet.pages[i].window;if(!window || !gui_.windows.contains(window))continue;
        auto& page=gui_.windows.at(window);const bool show=i==index;
        if(show)page.style|=0x10000000U;else page.style&=~0x10000000U;
        page.visible=show;present_gui(window);if(native_gui_)show_native_window(window,show,false);
    }
    if(const auto tab=gui_.windows.find(sheet.tab);tab!=gui_.windows.end() && tab->second.tab){
        tab->second.selection=index==no_page?-1:static_cast<std::int32_t>(index);tab->second.tab->focus=tab->second.selection;++tab->second.tab->revision;present_gui(sheet.tab);
    }
    if(index==no_page)return;
    const auto& page=sheet.pages[index];
    if(wizard_header(sheet.flags)){
        const bool header=!(page.flags&psp_hideheader);
        for(const auto id:{id_header_title,id_header_subtitle,id_header_line})if(const auto child=gui_child(handle,id)){
            auto& window=gui_.windows.at(child);
            if(id==id_header_title)window.title=page.header_title;else if(id==id_header_subtitle)window.title=page.header_subtitle;
            if(header)window.style|=0x10000000U;else window.style&=~0x10000000U;
            window.visible=header;present_gui(child);if(native_gui_)show_native_window(child,header,false);
        }
    }
    // PSP_HASHELP 決定作用頁的說明按鈕是否可用。
    set_property_sheet_button(handle,9,std::nullopt,(page.flags&psp_hashelp)!=0);
}
std::optional<std::uint64_t> WindowsServices::property_sheet_query(GuestMemory& memory,std::uint64_t handle,std::uint32_t message,std::uint64_t wp,std::uint64_t lp){
    auto& sheet=gui_.property_sheets.at(handle);auto& root=gui_.windows.at(handle);
    const auto valid=[&](std::uint64_t index){return index<sheet.pages.size();};
    const auto same_id=[&](std::uint64_t a,std::uint64_t b){return x86_?static_cast<std::uint32_t>(a)==static_cast<std::uint32_t>(b):a==b;};
    const auto find=[&](auto predicate)->std::uint64_t{for(std::size_t i=0;i<sheet.pages.size();++i)if(predicate(sheet.pages[i]))return i;return UINT64_MAX;};
    const auto text=[&](std::uint64_t pointer,bool unicode){return property_sheet_text(memory,sheet.instance,pointer,unicode);};
    const auto wizard_id=[](std::uint64_t bit)->std::uint32_t{return bit==1?id_back:bit==2?id_next:bit==4?id_finish:bit==0x10?2U:0U;};
    switch(message){
    case 0x468:case 0x46d: // PSM_CHANGED／PSM_UNCHANGED
        for(auto& page:sheet.pages)if(page.window && page.window==wp)page.dirty=message==0x468;
        set_property_sheet_button(handle,id_apply,std::nullopt,std::any_of(sheet.pages.begin(),sheet.pages.end(),[](const auto& page){return page.dirty;}));
        return 0;
    case 0x469:sheet.restart|=2;return 0; // PSM_RESTARTWINDOWS → ID_PSRESTARTWINDOWS
    case 0x46a:sheet.restart|=3;return 0; // PSM_REBOOTSYSTEM → ID_PSREBOOTSYSTEM
    case 0x46b:{ // PSM_CANCELTOCLOSE
        static const std::u16string close=u"Close";
        set_property_sheet_button(handle,2,std::nullopt,false);set_property_sheet_button(handle,1,std::nullopt,std::nullopt,&close);return 0;
    }
    case 0x46f:case 0x478:{ // PSM_SETTITLEA／W：lParam 可為屬性表模組的字串資源 ID。
        auto title=text(lp,message==0x478);if(wp&psh_proptitle)title+=u" Properties";
        sheet.title=title;root.title=std::move(title);present_gui(handle);return 0;
    }
    case 0x470:sheet.wizard_buttons=static_cast<std::uint32_t>(lp&15U);update_property_wizard_buttons(handle);return 0; // PSM_SETWIZBUTTONS
    case 0x473:case 0x479:{ // PSM_SETFINISHTEXTA／W：顯示並啟用完成鍵，隱藏上一步與下一步。
        const auto value=text(lp,message==0x479);
        set_property_sheet_button(handle,id_finish,true,true,&value);set_property_sheet_button(handle,id_back,false,std::nullopt);set_property_sheet_button(handle,id_next,false,std::nullopt);
        root.default_id=id_finish;return 0;
    }
    case 0x474:return sheet.tab; // PSM_GETTABCONTROL
    case 0x476:return sheet.closed || !valid(sheet.selected)?0:sheet.pages[sheet.selected].window; // PSM_GETCURRENTPAGEHWND
    case 0x47d:case 0x47e:case 0x47f:case 0x480:{ // PSM_SETHEADERTITLE／PSM_SETHEADERSUBTITLE
        if(!valid(wp))return 0;auto& page=sheet.pages[static_cast<std::size_t>(wp)];
        (message<0x47f?page.header_title:page.header_subtitle)=text(lp,message==0x47e || message==0x480);
        if(wp==sheet.selected)select_property_page(handle,sheet.selected);
        return 0;
    }
    case 0x481:return find([&](const auto& page){return page.window && page.window==wp;}); // PSM_HWNDTOINDEX
    case 0x482:return valid(wp)?sheet.pages[static_cast<std::size_t>(wp)].window:0;       // PSM_INDEXTOHWND
    case 0x483:return find([&](const auto& page){return page.handle==lp;});               // PSM_PAGETOINDEX
    case 0x484:return valid(wp)?sheet.pages[static_cast<std::size_t>(wp)].handle:0;       // PSM_INDEXTOPAGE
    case 0x485:return find([&](const auto& page){return same_id(page.resource,lp);});     // PSM_IDTOINDEX
    case 0x486:return valid(wp)?sheet.pages[static_cast<std::size_t>(wp)].resource:0;     // PSM_INDEXTOID
    case 0x487:return sheet.closed?sheet.result:UINT64_MAX;                               // PSM_GETRESULT
    case 0x488:{ // PSM_RECALCPAGESIZES：以目前頁面重算頁面尺寸，並讓已建立的頁面填滿頁面區域。
        sheet.width=sheet.height=0;for(const auto& page:sheet.pages){sheet.width=std::max(sheet.width,page.width);sheet.height=std::max(sheet.height,page.height);}
        for(std::size_t i=0;i<sheet.pages.size();++i)if(const auto window=sheet.pages[i].window;window && gui_.windows.contains(window)){
            const auto rect=property_page_rect(handle,i);auto& page=gui_.windows.at(window);
            page.x=rect[0];page.y=rect[1];page.width=static_cast<std::uint32_t>(rect[2]);page.height=static_cast<std::uint32_t>(rect[3]);present_gui(window);
        }
        return 1;
    }
    case 0x489:{const auto value=text(lp,true);set_property_sheet_button(handle,id_next,std::nullopt,std::nullopt,&value);return 0;} // PSM_SETNEXTTEXTW
    case 0x48a:case 0x48b: // PSM_SHOWWIZBUTTONS／PSM_ENABLEWIZBUTTONS：wParam 為狀態、lParam 為要變更的按鈕遮罩。
        for(const std::uint64_t bit:{1U,2U,4U,0x10U})if(lp&bit){const bool on=(wp&bit)!=0;
            if(message==0x48a)set_property_sheet_button(handle,wizard_id(bit),on,std::nullopt);else set_property_sheet_button(handle,wizard_id(bit),std::nullopt,on);}
        if(message==0x48b)sheet.wizard_buttons=(sheet.wizard_buttons&~static_cast<std::uint32_t>(lp&7U))|static_cast<std::uint32_t>(wp&lp&7U);
        return 0;
    case 0x48c:{ // PSM_SETBUTTONTEXTW
        const auto id=wizard_id(wp);if(!id)return 0;const auto value=text(lp,true);set_property_sheet_button(handle,id,std::nullopt,std::nullopt,&value);return 0;
    }
    default:return std::nullopt;
    }
}
std::optional<std::uint32_t> WindowsServices::resume_property_sheet(GuestState& state,GuestMemory& memory,const CallbackFrame& frame,std::uint64_t value){
    return advance_property_sheet(state,memory,frame.value,value);
}
std::optional<std::uint32_t> WindowsServices::advance_property_sheet(GuestState& state,GuestMemory& memory,std::uint64_t handle,std::uint64_t value){
    const auto found=gui_.property_sheets.find(handle);
    if(found!=gui_.property_sheets.end() && found->second.phase==sheet_precreate)return create_property_sheet_window(state,memory,handle);
    if(found==gui_.property_sheets.end() || !gui_.windows.contains(handle)){complete_call(state,memory,0);return std::nullopt;}
    auto& sheet=found->second;auto& root=gui_.windows.at(handle);
    const unsigned unit=x86_?4:8;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto lresult=[&](std::uint64_t v){return x86_?static_cast<std::int64_t>(static_cast<std::int32_t>(v)):static_cast<std::int64_t>(v);};
    const auto same_id=[&](std::uint64_t a,std::uint64_t b){return x86_?static_cast<std::uint32_t>(a)==static_cast<std::uint32_t>(b):a==b;};
    const auto alive=[&](std::size_t i){return i<sheet.pages.size() && sheet.pages[i].window && gui_.windows.contains(sheet.pages[i].window);};
    const auto find_id=[&](std::uint64_t id){for(std::size_t i=0;i<sheet.pages.size();++i)if(same_id(sheet.pages[i].resource,id))return i;return no_page;};
    const auto done=[&](std::uint64_t result)->std::optional<std::uint32_t>{sheet.phase=0;complete_call(state,memory,sheet.action==act_key?1:result);return std::nullopt;};
    const auto call=[&](std::vector<GuestCallback> callbacks,std::uint32_t phase)->std::optional<std::uint32_t>{
        sheet.phase=phase;start_callbacks(state,memory,std::move(callbacks),Continuation::GuiPropertySheet,handle);return std::nullopt;
    };
    // PSHNOTIFY：hdr.hwndFrom 為屬性表、idFrom 為 0、lParam 依通知而定（套用時是否關閉、重設時是否來自關閉鈕）。
    const auto notify=[&](std::size_t index,std::int32_t code,std::uint32_t phase,std::uint64_t parameter)->std::optional<std::uint32_t>{
        const auto window=sheet.pages[index].window;
        memory.write(GuestAddress{sheet.notification},std::array<std::uint8_t,32>{});
        memory.store(GuestAddress{sheet.notification},bits,handle);memory.store(GuestAddress{sheet.notification+unit*2},32,static_cast<std::uint32_t>(code));
        memory.store(GuestAddress{sheet.notification+(x86_?12:24)},bits,parameter);
        return call({{gui_.windows.at(window).procedure,{window,0x4e,0,sheet.notification}}},phase);
    };
    const auto create_window=[&]()->std::optional<std::uint32_t>{
        const auto& page=sheet.pages[sheet.target];const bool indirect=(page.flags&1U)!=0;
        const auto api=page.wide?(indirect?"CreateDialogIndirectParamW":"CreateDialogParamW"):(indirect?"CreateDialogIndirectParamA":"CreateDialogParamA");
        return call({{resolve("user32.dll",api).value,{page.instance,page.resource,handle,page.procedure,page.descriptor}}},page_create);
    };
    // PSP_USECALLBACK：建立頁面視窗前送 PSPCB_CREATE，傳回 FALSE 即不建立。
    const auto create=[&]()->std::optional<std::uint32_t>{
        const auto& page=sheet.pages[sheet.target];
        if(page.callback)return call({{page.callback,{0,2,page.descriptor}}},page_precreate);
        return create_window();
    };
    const auto activate=[&]()->std::optional<std::uint32_t>{
        if(!alive(sheet.target)){sheet.pages[sheet.target].window=0;return create();}
        return notify(sheet.target,-200,page_activate,0);
    };
    const auto end_sheet=[&]{
        sheet.result=sheet.restart?sheet.restart:sheet.saved?1:0;
        // 非模態屬性表不自行關閉；呼叫端以 PSM_GETCURRENTPAGEHWND 為 NULL 判斷結束後銷毀。
        if(root.modal){root.ended=true;root.dialog_result=sheet.result;}else sheet.closed=true;
    };
    const auto fail_init=[&]()->std::optional<std::uint32_t>{
        if(root.modal){root.ended=true;root.dialog_result=UINT64_MAX;}else{sheet.closed=true;sheet.result=UINT64_MAX;}
        return done(0);
    };
    // 先建立 PSP_PREMATURE 頁面（不啟用），再啟用起始頁。
    const auto init_pages=[&]()->std::optional<std::uint32_t>{
        while(sheet.index<sheet.pages.size() && (!(sheet.pages[sheet.index].flags&psp_premature) || alive(sheet.index)))++sheet.index;
        if(sheet.index<sheet.pages.size()){sheet.premature=true;sheet.target=sheet.index;return create();}
        sheet.premature=false;sheet.target=sheet.start;sheet.direction=1;sheet.steps=0;return activate();
    };
    const auto creation_failed=[&]()->std::optional<std::uint32_t>{
        if(sheet.action==act_init){if(sheet.premature){++sheet.index;return init_pages();}return fail_init();}
        if(sheet.action==act_tab_change)select_property_page(handle,sheet.selected);
        if(sheet.action==act_remove){sheet.phase=0;return std::nullopt;}
        return done(0);
    };
    const auto apply_next=[&]()->std::optional<std::uint32_t>{
        while(sheet.index<sheet.pages.size() && !alive(sheet.index))++sheet.index;
        if(sheet.index<sheet.pages.size())return notify(sheet.index,-202,page_apply,sheet.action==act_ok?1:0);
        sheet.saved=true;set_property_sheet_button(handle,id_apply,std::nullopt,false);
        if(sheet.action==act_ok)end_sheet();
        return done(1);
    };
    const auto reset_next=[&]()->std::optional<std::uint32_t>{
        while(sheet.index<sheet.pages.size() && !alive(sheet.index))++sheet.index;
        if(sheet.index<sheet.pages.size())return notify(sheet.index,-203,page_reset,sheet.close_button?1:0);
        end_sheet();return done(1);
    };
    const auto siblings_next=[&]()->std::optional<std::uint32_t>{
        while(sheet.index<sheet.pages.size() && !alive(sheet.index))++sheet.index;
        if(sheet.index>=sheet.pages.size())return done(0);
        const auto window=sheet.pages[sheet.index].window;
        return call({{gui_.windows.at(window).procedure,{window,0x46c,sheet.query_wparam,sheet.query_lparam}}},page_siblings);
    };
    // 移除頁面：銷毀頁面視窗並以 DestroyPropertySheetPage 釋放（PSPCB_RELEASE 與 pcRefParent 由該處理）。
    const auto remove_page=[&]()->std::optional<std::uint32_t>{
        const auto it=std::find_if(sheet.pages.begin(),sheet.pages.end(),[&](const auto& page){return page.handle==sheet.removed;});
        if(it==sheet.pages.end())return done(0);
        const auto index=static_cast<std::size_t>(it-sheet.pages.begin());const auto page=*it;sheet.pages.erase(it);
        if(sheet.selected==index)sheet.selected=no_page;else if(sheet.selected!=no_page && sheet.selected>index)--sheet.selected;
        if(const auto tab=gui_.windows.find(sheet.tab);tab!=gui_.windows.end() && tab->second.tab && index<tab->second.tab->items.size())
            tab->second.tab->items.erase(tab->second.tab->items.begin()+static_cast<std::ptrdiff_t>(index));
        select_property_page(handle,sheet.selected);
        std::vector<GuestCallback> callbacks;
        if(page.window && gui_.windows.contains(page.window))callbacks.push_back({resolve("user32.dll","DestroyWindow").value,{page.window}});
        if(const auto entry=gui_.property_pages.find(page.handle);entry!=gui_.property_pages.end()){
            entry->second.used=false;callbacks.push_back({resolve("comctl32.dll","DestroyPropertySheetPage").value,{page.handle}});
        }
        return call(std::move(callbacks),page_remove);
    };
    const auto activated=[&](std::uint64_t result)->std::optional<std::uint32_t>{
        const auto answer=lresult(result);
        if(!answer){
            select_property_page(handle,sheet.target);
            if(sheet.action==act_remove)return remove_page();
            return done(sheet.action==act_ok || sheet.action==act_apply?0:1);
        }
        // 精靈依按鈕方向略過傳回 -1 的頁面，或跳到傳回的資源 ID；初始化時一般屬性表也找下一個可用頁。
        if((wizard(sheet.flags) && sheet.direction) || sheet.action==act_init){
            const auto next=answer==-1?(sheet.direction<0?(sheet.target?sheet.target-1:no_page):sheet.target+1):find_id(result);
            if(next<sheet.pages.size() && ++sheet.steps<=sheet.pages.size()){sheet.target=next;return activate();}
        }
        if(sheet.action==act_tab_change)select_property_page(handle,sheet.selected);
        if(sheet.action==act_remove)return remove_page();
        return done(0);
    };
    switch(sheet.phase){
    case sheet_layout:
        if(sheet.callback)return call({{sheet.callback,{handle,1,0}}},sheet_initialized);
        sheet.index=0;return init_pages();
    case sheet_initialized:sheet.index=0;return init_pages();
    case page_precreate:if(!value)return creation_failed();return create_window();
    case page_create:{
        if(!value || !gui_.windows.contains(value))return creation_failed();
        auto& page=sheet.pages[sheet.target];page.window=value;
        // 頁面固定為屬性表的隱藏子視窗；外框樣式改為子對話方塊。
        auto& window=gui_.windows.at(value);window.parent=handle;window.owner=0;window.visible=false;
        window.style=(window.style&~0x98cc0000U)|0x40000000U;window.ex_style|=0x10000U;
        gui_set_window_enabled(window,true);window.frame_insets.reset();gui_refresh_frame(window);
        const auto rect=property_page_rect(handle,sheet.target);
        const auto v=[](std::int32_t x){return static_cast<std::uint64_t>(static_cast<std::int64_t>(x));};
        return call({{resolve("user32.dll","SetWindowPos").value,{value,0,v(rect[0]),v(rect[1]),v(rect[2]),v(rect[3]),0x10}}},page_place);
    }
    case page_place:
        if(sheet.premature){++sheet.index;return init_pages();}
        if(!alive(sheet.target))return creation_failed();
        return notify(sheet.target,-200,page_activate,0);
    case page_activate:return activated(value);
    case page_kill:
        if(value)return done(sheet.action==act_tab_changing?1:0);
        switch(sheet.action){
        case act_tab_changing:return done(0);
        case act_ok:case act_apply:sheet.index=0;return apply_next();
        case act_back:case act_next:return notify(sheet.selected,sheet.action==act_back?-206:-207,page_wizard,0);
        default:sheet.direction=0;sheet.steps=0;return activate();
        }
    case page_wizard:{
        // PSN_WIZBACK／PSN_WIZNEXT：-1 留在本頁、0 為相鄰頁、其他值為目標頁的資源 ID。
        const auto answer=lresult(value);if(answer==-1)return done(0);
        const auto next=answer?find_id(value):sheet.action==act_back?(sheet.selected?sheet.selected-1:no_page):sheet.selected+1;
        if(next>=sheet.pages.size())return done(0);
        sheet.target=next;sheet.direction=sheet.action==act_back?-1:1;sheet.steps=0;return activate();
    }
    case page_finish:
        if(value)return done(0); // 非零（或視窗代碼）阻止結束
        sheet.saved=true;end_sheet();return done(1);
    case page_apply:{
        const auto answer=lresult(value);
        if(answer==1){sheet.target=sheet.index;sheet.direction=0;sheet.steps=0;return activate();} // PSNRET_INVALID：回到該頁
        if(answer==2)return done(0);                                                          // PSNRET_INVALID_NOCHANGEPAGE
        sheet.pages[sheet.index].dirty=false;++sheet.index;return apply_next();
    }
    case page_query_cancel:if(value)return done(0);sheet.index=0;return reset_next();
    case page_reset:++sheet.index;return reset_next();
    case page_help:case page_remove:return done(0);
    case page_siblings:if(value)return done(value);++sheet.index;return siblings_next();
    default:break;
    }
    switch(sheet.action){
    case act_init:{
        if(wizard(sheet.flags))update_property_wizard_buttons(handle);
        // 呼叫端可能在預設處理前縮小分頁控制項（MFC 即如此）；依最大頁面放大分頁，並同步移動按鈕與屬性表。
        std::vector<GuestCallback> layout;
        if(!wizard(sheet.flags) && gui_.windows.contains(sheet.tab)){
            auto& tab=gui_.windows.at(sheet.tab);layout_gui_tab(tab);const auto d=tab.tab->display;
            const auto need_w=static_cast<std::int64_t>(sheet.width)+2*pad+d[0]+(static_cast<std::int64_t>(tab.width)-d[2]);
            const auto need_h=static_cast<std::int64_t>(sheet.height)+2*pad+d[1]+(static_cast<std::int64_t>(tab.height)-d[3]);
            const auto dw=std::max<std::int64_t>(0,need_w-tab.width),dh=std::max<std::int64_t>(0,need_h-tab.height);
            if(dw || dh){
                const auto position=resolve("user32.dll","SetWindowPos").value;const auto v=[](std::int64_t x){return static_cast<std::uint64_t>(x);};
                layout.push_back({position,{sheet.tab,0,0,0,v(tab.width+dw),v(tab.height+dh),0x16}});
                for(const auto id:{1U,2U,9U,id_apply})if(const auto child=gui_child(handle,id)){const auto& window=gui_.windows.at(child);layout.push_back({position,{child,0,v(window.x+dw),v(window.y+dh),0,0,0x15}});}
                const auto outer=gui_outer_size(root);layout.push_back({position,{handle,0,0,0,v(outer[0]+dw),v(outer[1]+dh),0x16}});
            }
        }
        if(!layout.empty())return call(std::move(layout),sheet_layout);
        if(sheet.callback)return call({{sheet.callback,{handle,1,0}}},sheet_initialized); // PSCB_INITIALIZED
        sheet.index=0;return init_pages();
    }
    case act_select:case act_key:
        if(sheet.target==sheet.selected && alive(sheet.selected))return done(1);
        if(alive(sheet.selected))return notify(sheet.selected,-201,page_kill,0);
        sheet.direction=0;sheet.steps=0;return activate();
    case act_tab_changing:if(alive(sheet.selected))return notify(sheet.selected,-201,page_kill,0);return done(0);
    case act_tab_change:if(sheet.target==sheet.selected)return done(0);sheet.direction=0;sheet.steps=0;return activate();
    case act_ok:case act_apply:if(alive(sheet.selected))return notify(sheet.selected,-201,page_kill,0);sheet.index=0;return apply_next();
    case act_cancel:if(alive(sheet.selected))return notify(sheet.selected,-209,page_query_cancel,0);sheet.index=0;return reset_next();
    case act_help:if(alive(sheet.selected))return notify(sheet.selected,-205,page_help,0);return done(0);
    case act_back:case act_next:if(alive(sheet.selected))return notify(sheet.selected,-201,page_kill,0);return done(0);
    case act_finish:if(alive(sheet.selected))return notify(sheet.selected,-208,page_finish,0);return done(0);
    case act_siblings:sheet.index=0;return siblings_next();
    case act_add:sheet.direction=0;sheet.steps=0;return activate();
    case act_remove:{
        // 移除作用頁時先切換到下一頁（沒有時改前一頁）。
        const auto it=std::find_if(sheet.pages.begin(),sheet.pages.end(),[&](const auto& page){return page.handle==sheet.removed;});
        if(it==sheet.pages.end())return done(0);
        const auto index=static_cast<std::size_t>(it-sheet.pages.begin());
        if(index==sheet.selected){
            const auto other=index+1<sheet.pages.size()?index+1:index?index-1:no_page;
            if(other!=no_page){sheet.target=other;sheet.direction=0;sheet.steps=0;return activate();}
        }
        return remove_page();
    }
    default:return done(0);
    }
}
std::optional<std::uint32_t> WindowsServices::create_property_sheet_window(GuestState& state,GuestMemory& memory,std::uint64_t handle){
    auto& sheet=gui_.property_sheets.at(handle);const bool wide=sheet.wide;sheet.phase=0;
    // PSCB_PRECREATE 可能改寫範本的樣式；建立時採用改寫後的值。
    if(sheet.templ){sheet.style=static_cast<std::uint32_t>(memory.load(GuestAddress{sheet.templ},32));sheet.ex_style=static_cast<std::uint32_t>(memory.load(GuestAddress{sheet.templ+4},32));}
    const bool wiz=wizard(sheet.flags),header=wizard_header(sheet.flags),child_sheet=(sheet.style&0x40000000U)!=0;
    const bool help=(sheet.flags&psh_hashelp) || std::any_of(sheet.pages.begin(),sheet.pages.end(),[](const auto& page){return (page.flags&psp_hashelp)!=0;});
    const bool apply=!wiz && !(sheet.flags&psh_noapplynow),has_finish=(sheet.flags&psh_wizardhasfinish)!=0;
    const auto dpi=effective_dpi_context();const unsigned unit=x86_?4:8;
    std::vector<GuiWindowCreation> children;
    const auto add=[&](GuiWindow child,std::u16string_view name,std::u16string_view cls){
        child.dpi_context=dpi;child.thread=threads_.current;child.parent=handle;child.class_name=std::u16string(name);child.control_class=std::u16string(cls);
        child.builtin=true;child.procedure=stock_gui_proc(cls,wide);child.visible=(child.style&0x10000000U)!=0;
        const auto created=allocate_gui_window();children.push_back({created,std::move(child),wide});return created;
    };
    const std::int32_t page_w=std::max<std::int32_t>(static_cast<std::int32_t>(sheet.width),wiz?0:360),page_h=std::max<std::int32_t>(static_cast<std::int32_t>(sheet.height),wiz?0:200);
    const std::int32_t row=wiz?2*button_width+(button_gap+button_width)*(1+(has_finish?1:0)+(help?1:0)):(2+(apply?1:0)+(help?1:0))*(button_width+button_gap)-button_gap;
    // 分頁控制項保存每頁的分頁項目；精靈也保留（隱藏），供 TCM_GETITEMCOUNT 等查詢。
    GuiWindow tab;tab.id=id_tab;tab.style=wiz?0x44010200U:0x54010200U;tab.x=margin;tab.y=margin;tab.tab.emplace();
    for(const auto& page:sheet.pages){GuiTabItem item;item.identity=gui_.next_item++;item.text=page.title;item.data.resize(unit);tab.tab->items.push_back(std::move(item));}
    tab.selection=static_cast<std::int32_t>(sheet.start);tab.tab->focus=tab.selection;
    std::int32_t client_w{},buttons_y{};
    if(!wiz){
        client_w=std::max(2*margin+page_w+2*(2+pad),2*margin+row);
        tab.width=static_cast<std::uint32_t>(client_w-2*margin);tab.height=1000;layout_gui_tab(tab);
        tab.height=static_cast<std::uint32_t>(tab.tab->display[1]+2*pad+page_h+2);
        buttons_y=margin+static_cast<std::int32_t>(tab.height)+margin;
    }else{
        client_w=std::max(2*margin+page_w,2*margin+row);
        const std::int32_t top=header?header_height+1+margin:margin,line_y=top+page_h+margin;
        tab.width=tab.height=1;buttons_y=line_y+2+9;
        GuiWindow line;line.id=id_line;line.style=0x50000010U;line.y=line_y;line.width=static_cast<std::uint32_t>(client_w);line.height=2;add(std::move(line),u"static",u"static");
        if(header){
            GuiWindow title;title.id=id_header_title;title.style=0x50000080U;title.x=16;title.y=10;title.width=static_cast<std::uint32_t>(std::max(0,client_w-32));title.height=18;add(std::move(title),u"static",u"static");
            GuiWindow subtitle;subtitle.id=id_header_subtitle;subtitle.style=0x50000080U;subtitle.x=32;subtitle.y=30;subtitle.width=static_cast<std::uint32_t>(std::max(0,client_w-48));subtitle.height=24;add(std::move(subtitle),u"static",u"static");
            GuiWindow rule;rule.id=id_header_line;rule.style=0x50000010U;rule.y=header_height;rule.width=static_cast<std::uint32_t>(client_w);rule.height=2;add(std::move(rule),u"static",u"static");
        }
    }
    sheet.tab=add(std::move(tab),u"SysTabControl32",u"systabcontrol32");
    const auto button=[&](std::uint32_t id,std::u16string title,std::int32_t x,bool visible,bool enabled,bool preferred){
        GuiWindow child;child.id=id;child.title=std::move(title);child.style=(visible?0x50010000U:0x40010000U)|(preferred?1U:0U);
        child.x=x;child.y=buttons_y;child.width=button_width;child.height=button_height;gui_set_window_enabled(child,enabled);add(std::move(child),u"button",u"button");
    };
    std::int32_t x=client_w-margin;const auto take=[&](std::int32_t gap){x-=button_width;const auto at=x;x-=gap;return at;};
    if(!wiz){
        // 由右至左：說明、套用、取消、確定。
        if(help)button(9,u"Help",take(button_gap),true,true,false);
        if(apply)button(id_apply,u"Apply",take(button_gap),true,false,false);
        button(2,u"Cancel",take(button_gap),true,true,false);
        button(1,u"OK",take(button_gap),true,true,true);
    }else{
        // 上一步與下一步相鄰；沒有 PSH_WIZARDHASFINISH 時完成鍵與下一步共用位置。
        if(help)button(9,u"Help",take(button_gap),true,true,false);
        button(2,u"Cancel",take(button_gap),true,true,false);
        if(has_finish)button(id_finish,u"Finish",take(button_gap),true,false,false);
        const auto next=take(0);button(id_next,u"Next >",next,true,true,true);
        if(!has_finish)button(id_finish,u"Finish",next,false,false,false);
        button(id_back,u"< Back",take(0),true,true,false);
    }
    GuiWindow root;root.dpi_context=dpi;root.thread=threads_.current;root.dialog=true;root.modal=!(sheet.flags&psh_modeless) && !child_sheet;
    root.owner=child_sheet?0:sheet.owner;root.parent=child_sheet?sheet.owner:0;root.class_name=u"#32770";root.style=sheet.style;root.ex_style=sheet.ex_style;
    root.procedure=resolve("user32.dll",wide?"DefDlgProcW":"DefDlgProcA").value;root.extra.resize(40);root.title=sheet.title;
    root.x=child_sheet?0:80;root.y=child_sheet?0:80;root.width=static_cast<std::uint32_t>(client_w);root.height=static_cast<std::uint32_t>(buttons_y+button_height+margin);
    root.default_id=wiz?id_next:1;root.window_icon=sheet.icon;root.window_small_icon=sheet.icon;
    std::vector<GuiWindowCreation> plans;plans.reserve(children.size()+1);plans.push_back({handle,std::move(root),wide});
    for(auto& child:children)plans.push_back(std::move(child));
    return start_gui_creation(state,memory,std::move(plans),0);
}
std::optional<std::uint32_t> WindowsServices::invoke_property_sheet(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const bool wide=service.symbol.ends_with('W');
    const unsigned unit=x86_?4:8;const auto bits=static_cast<std::uint8_t>(unit*8);
    if(service.symbol.starts_with("DefDlgProc")){
        const auto handle=arg(0);auto& sheet=gui_.property_sheets.at(handle);const auto message=static_cast<std::uint32_t>(arg(1));const auto wp=arg(2),lp=arg(3);
        const auto reply=[&](std::uint64_t value)->std::optional<std::uint32_t>{arg.return_to(state,value);return std::nullopt;};
        const auto start=[&](std::uint32_t action)->std::optional<std::uint32_t>{
            if(sheet.phase || sheet.closed)return reply(0);
            sheet.action=action;return advance_property_sheet(state,memory,handle,0);
        };
        const auto index_of_handle=[&](std::uint64_t page){for(std::size_t i=0;i<sheet.pages.size();++i)if(sheet.pages[i].handle==page)return i;return no_page;};
        if(message==0x81)return reply(1);
        if(message==0x82){discard_property_sheet(memory,state,handle);return reply(0);}
        if(message==2){
            // 先結束頁面視窗，再以 DestroyPropertySheetPage 釋放所有頁面。
            std::vector<GuestCallback> callbacks;
            for(auto i=sheet.pages.rbegin();i!=sheet.pages.rend();++i)if(i->window && gui_.windows.contains(i->window)){
                const auto procedure=gui_.windows.at(i->window).procedure;callbacks.push_back({procedure,{i->window,2,0,0}});callbacks.push_back({procedure,{i->window,0x82,0,0}});
            }
            for(const auto& page:sheet.pages)if(const auto entry=gui_.property_pages.find(page.handle);entry!=gui_.property_pages.end()){
                entry->second.used=false;callbacks.push_back({resolve("comctl32.dll","DestroyPropertySheetPage").value,{page.handle}});
            }
            sheet.pages.clear();sheet.selected=no_page;sheet.closed=true;
            start_callbacks(state,memory,std::move(callbacks),Continuation::Return,0);return std::nullopt;
        }
        if(const auto value=property_sheet_query(memory,handle,message,wp,lp))return reply(*value);
        switch(message){
        case 0x110:if(sheet.phase)return reply(0);sheet.action=act_init;return advance_property_sheet(state,memory,handle,0);
        case 0x465:case 0x472:{ // PSM_SETCURSEL（索引或 HPROPSHEETPAGE）／PSM_SETCURSELID
            std::size_t index=no_page;
            if(message==0x472){for(std::size_t i=0;i<sheet.pages.size();++i)if(x86_?static_cast<std::uint32_t>(sheet.pages[i].resource)==static_cast<std::uint32_t>(lp):sheet.pages[i].resource==lp){index=i;break;}}
            else index=lp?index_of_handle(lp):static_cast<std::size_t>(wp);
            if(index>=sheet.pages.size())return reply(0);
            if(sheet.phase || sheet.closed)return reply(0);
            sheet.target=index;return start(act_select);
        }
        case 0x4e:{ // 分頁控制項的 TCN_SELCHANGING 可否決切換，TCN_SELCHANGE 啟用新頁。
            if(!lp || !sheet.tab || memory.load(GuestAddress{lp},bits)!=sheet.tab)return reply(0);
            const auto code=static_cast<std::int32_t>(memory.load(GuestAddress{lp+unit*2},32));
            if(code==-552)return start(act_tab_changing);
            if(code==-551){const auto tab=gui_.windows.find(sheet.tab);if(tab==gui_.windows.end() || tab->second.selection<0)return reply(0);
                if(sheet.phase || sheet.closed)return reply(0);sheet.target=static_cast<std::size_t>(tab->second.selection);return start(act_tab_change);}
            return reply(0);
        }
        case 0x111:{
            auto id=static_cast<std::uint32_t>(wp&65535U);if(((wp>>16)&65535U)>1U)return reply(0);
            const bool wiz=wizard(sheet.flags);if(wiz && id==1)id=static_cast<std::uint32_t>(gui_.windows.at(handle).default_id);
            const auto enabled=[&](std::uint32_t button){const auto child=gui_child(handle,button);return !child || gui_.windows.at(child).enabled;};
            switch(id){
            case 1:return start(act_ok);
            case 2:sheet.close_button=false;return start(act_cancel);
            case 9:return start(act_help);
            case id_apply:return enabled(id)?start(act_apply):reply(0);
            case id_back:return wiz && enabled(id)?start(act_back):reply(0);
            case id_next:return wiz && enabled(id)?start(act_next):reply(0);
            case id_finish:return wiz && enabled(id)?start(act_finish):reply(0);
            default:break;
            }
            return reply(0);
        }
        case 0x10:sheet.close_button=true;return start(act_cancel);
        case 0x46e:return start(act_apply); // PSM_APPLY
        case 0x471:{ // PSM_PRESSBUTTON：PSBTN_BACK…PSBTN_HELP
            // 與點按按鈕相同，投遞按鈕的 WM_COMMAND（BN_CLICKED，lParam 為按鈕視窗）給屬性表，
            // 子類別化屬性表的呼叫端（MFC 以此記下強制回應結果）先看到命令，再由本程序執行動作。
            static constexpr std::uint32_t ids[]{id_back,id_next,id_finish,1,id_apply,2,9};
            if(wp>6 || sheet.closed)return reply(0);
            const auto id=ids[wp];enqueue_gui_message({handle,id,gui_child(handle,id),0x111});return reply(0);
        }
        case 0x46c:if(sheet.phase || sheet.closed)return reply(0);sheet.query_wparam=wp;sheet.query_lparam=lp;return start(act_siblings); // PSM_QUERYSIBLINGS
        case 0x467:case 0x477:{ // PSM_ADDPAGE／PSM_INSERTPAGE（wParam 為插入位置或其後的 HPROPSHEETPAGE）
            if(sheet.phase || sheet.closed)return reply(0);
            const auto entry=gui_.property_pages.find(lp);
            if(entry==gui_.property_pages.end() || entry->second.used || entry->second.phase || sheet.pages.size()>=128)return reply(0);
            std::size_t index=sheet.pages.size();
            if(message==0x477){if(wp<65536)index=std::min<std::size_t>(static_cast<std::size_t>(wp),sheet.pages.size());else{const auto after=index_of_handle(wp);if(after==no_page)return reply(0);index=after+1;}}
            auto page=entry->second;page.window=0;page.dirty=false;entry->second.used=true;
            sheet.pages.insert(sheet.pages.begin()+static_cast<std::ptrdiff_t>(index),page);
            if(const auto tab=gui_.windows.find(sheet.tab);tab!=gui_.windows.end() && tab->second.tab){
                GuiTabItem item;item.identity=gui_.next_item++;item.text=page.title;item.data.resize(unit);
                auto& items=tab->second.tab->items;items.insert(items.begin()+static_cast<std::ptrdiff_t>(std::min(index,items.size())),std::move(item));
            }
            if(sheet.selected!=no_page && sheet.selected>=index)++sheet.selected;
            select_property_page(handle,sheet.selected);
            if(sheet.selected==no_page){sheet.target=index;return start(act_add);}
            return reply(1);
        }
        case 0x466:{ // PSM_REMOVEPAGE（索引或 HPROPSHEETPAGE）
            if(sheet.phase || sheet.closed)return reply(0);
            const auto index=lp?index_of_handle(lp):static_cast<std::size_t>(wp);if(index>=sheet.pages.size())return reply(0);
            sheet.removed=sheet.pages[index].handle;return start(act_remove);
        }
        case 0x475:{ // PSM_ISDIALOGMESSAGE：Ctrl+Tab／Ctrl+PgUp／Ctrl+PgDn 切換分頁，其餘交給頁面與對話方塊鍵盤處理。
            if(lp && !sheet.phase && !sheet.closed && !wizard(sheet.flags) && sheet.pages.size()>1 && sheet.selected!=no_page){
                const auto target=memory.load(GuestAddress{lp},bits),key=memory.load(GuestAddress{lp+unit*2},bits);
                const auto kind=static_cast<std::uint32_t>(memory.load(GuestAddress{lp+unit},32));
                const auto& keys=threads_.input_queue(threads_.current).keys;
                bool inside=false;for(auto window=target;window && !inside;){if(window==handle){inside=true;break;}const auto ancestor=gui_.windows.find(window);if(ancestor==gui_.windows.end())break;window=ancestor->second.parent;}
                if(inside && kind==0x100 && (key==9 || key==0x21 || key==0x22) && (keys[0x11]&0x80U)){
                    const bool back=key==0x21 || (key==9 && (keys[0x10]&0x80U));
                    sheet.target=(sheet.selected+(back?sheet.pages.size()-1:1))%sheet.pages.size();return start(act_key);
                }
            }
            const auto page=sheet.selected<sheet.pages.size() && !sheet.closed?sheet.pages[sheet.selected].window:0;
            start_callbacks(state,memory,{{resolve("internal-comctl-array","SheetDialogMessage").value,{handle,page,lp,sheet.wide}}},Continuation::ReturnCallback);
            return std::nullopt;
        }
        default:break;
        }
        // 其餘訊息（圖示、繪製、一般視窗訊息）沿用共用預設程序。
        start_callbacks(state,memory,{{resolve("user32.dll",wide?"DefWindowProcW":"DefWindowProcA").value,{handle,message,wp,lp}}},Continuation::ReturnCallback);return std::nullopt;
    }
    const auto fail=[&](std::uint32_t error)->std::optional<std::uint32_t>{last_error_=error;arg.return_to(state,UINT64_MAX);return std::nullopt;};
    const auto header=arg(0);if(!header)return fail(87);
    const auto size=memory.load(GuestAddress{header},32);if(size<(x86_?40U:72U) || size>1024)return fail(87);
    memory.check(GuestAddress{header},static_cast<std::size_t>(size),Access::Read);
    // PROPSHEETHEADER：hwndParent、hInstance、hIcon、pszCaption、nPages、nStartPage、ppsp、pfnCallback 依序排列。
    const auto field=[&](unsigned k){return memory.load(GuestAddress{header+8+k*unit},bits);};
    const auto flags=static_cast<std::uint32_t>(memory.load(GuestAddress{header+4},32));
    const auto owner=field(0),instance=field(1),count=memory.load(GuestAddress{header+8+4*unit},32);
    if((flags&6U)==6U)return fail(87);
    if(!count || count>128 || (owner && !gui_.windows.contains(owner)))return fail(87);
    std::uint64_t icon{};
    if(flags&6U){
        const auto source=field(2);
        icon=flags&2U?source:load_gui_icon(memory,instance,source,wide,16,16,false,false,false,0x8000U);
        if(!icon || !gui_.icons.contains(icon))return fail(flags&2U?6:last_error_);
    }
    GuiPropertySheet sheet;sheet.wide=wide;sheet.flags=flags;sheet.owner=owner;sheet.instance=instance;sheet.icon=icon;
    if(flags&psh_usecallback)sheet.callback=field(7);
    sheet.title=property_sheet_text(memory,instance,field(3),wide);if((flags&psh_proptitle) && !wizard(flags))sheet.title+=u" Properties";
    // PSH_PROPSHEETPAGE 的描述在此建立為屬性表擁有的 HPROPSHEETPAGE；結束時與呼叫端頁面同樣以 DestroyPropertySheetPage 釋放。
    std::vector<std::uint64_t> owned;
    const auto abandon=[&](std::uint32_t error)->std::optional<std::uint32_t>{
        for(const auto& page:sheet.pages)if(const auto entry=gui_.property_pages.find(page.handle);entry!=gui_.property_pages.end())entry->second.used=false;
        for(const auto page:owned)if(const auto entry=gui_.property_pages.find(page);entry!=gui_.property_pages.end()){
            if(const auto ref=entry->second.ref_parent){const auto value=memory.load(GuestAddress{ref},32);if(value)memory.store(GuestAddress{ref},32,value-1);}
            (void)free_heap(memory,entry->second.descriptor,state);gui_.property_pages.erase(entry);
        }
        release_gui_scratch(memory,state,sheet.scratch);return fail(error);
    };
    auto address=field(6);
    for(std::uint64_t i=0;i<count;++i){
        std::uint64_t page_handle{};
        if(!(flags&psh_propsheetpage)){
            page_handle=memory.load(GuestAddress{address},bits);address+=unit;
            const auto found=gui_.property_pages.find(page_handle);
            if(found==gui_.property_pages.end() || found->second.used || found->second.phase)return abandon(6);
        }else{
            std::uint32_t error{};auto page=read_property_page(memory,address,wide,error);if(!page)return abandon(error);
            if(gui_.property_pages.size()>=256)return abandon(8);
            const auto bytes=memory.load(GuestAddress{address},32);std::vector<std::uint8_t> data(static_cast<std::size_t>(bytes));memory.read(GuestAddress{address},data);
            const auto descriptor=allocate_heap(memory,bytes);if(!descriptor)return abandon(8);memory.write(GuestAddress{descriptor},data);
            page->descriptor=descriptor;page->handle=page_handle=gui_.next_object++;page->sheet_owned=true;
            if(page->ref_parent)memory.store(GuestAddress{page->ref_parent},32,memory.load(GuestAddress{page->ref_parent},32)+1);
            gui_.property_pages.emplace(page_handle,*page);owned.push_back(page_handle);address+=bytes;
        }
        auto& entry=gui_.property_pages.at(page_handle);entry.used=true;
        auto page=entry;page.window=0;page.dirty=false;
        sheet.width=std::max(sheet.width,page.width);sheet.height=std::max(sheet.height,page.height);sheet.pages.push_back(std::move(page));
    }
    if(flags&psh_usepstartpage){
        const auto name=property_sheet_text(memory,instance,field(5),wide);
        for(std::size_t i=0;i<sheet.pages.size();++i)if(sheet.pages[i].title==name){sheet.start=i;break;}
    }else{sheet.start=static_cast<std::size_t>(memory.load(GuestAddress{header+8+5*unit},32));if(sheet.start>=sheet.pages.size())sheet.start=0;}
    // comctl32 屬性表範本的樣式；精靈沒有系統功能表，說明鈕依 PSH_NOCONTEXTHELP／PSH_WIZARDCONTEXTHELP。
    const bool wiz=wizard(flags);
    sheet.style=0x80c800c4U;if(wiz)sheet.style&=~0x80000U;
    if(wiz?(flags&psh_wizardcontexthelp)!=0:!(flags&psh_nocontexthelp))sheet.style|=0x2000U;
    if(flags&psh_modeless)sheet.style|=0x10000000U;
    if(flags&psh_resizable)sheet.style=(sheet.style&~0x80U)|0x40000U;
    sheet.ex_style=0x10001U|((sheet.style&0x2000U)?0x400U:0U);
    std::vector<GuestCallback> callbacks;
    for(const auto page:owned)if(const auto& entry=gui_.property_pages.at(page);entry.callback)callbacks.push_back({entry.callback,{0,0,entry.descriptor}}); // PSPCB_ADDREF
    try{
        sheet.notification=allocate_gui_scratch(memory,sheet.scratch,{},32);
        if(sheet.callback){
            // PSCB_PRECREATE 收到 DLGTEMPLATE（含 DS_SETFONT 字型欄位），可改寫樣式與延伸樣式。
            std::vector<std::uint8_t> templ;
            const auto put16=[&](std::uint32_t value){templ.push_back(static_cast<std::uint8_t>(value));templ.push_back(static_cast<std::uint8_t>(value>>8));};
            const auto put32=[&](std::uint32_t value){put16(value&65535U);put16(value>>16);};
            put32(sheet.style);put32(sheet.ex_style);put16(0);put16(0);put16(0);
            put16(std::min<std::uint32_t>(32767,(sheet.width+40)/2));put16(std::min<std::uint32_t>(32767,(sheet.height+80)/2));put16(0);put16(0);put16(0);
            if(sheet.style&0x40U){put16(8);for(const char16_t c:u"MS Shell Dlg")put16(c);}
            sheet.templ=allocate_gui_scratch(memory,sheet.scratch,templ);
            callbacks.push_back({sheet.callback,{0,2,sheet.templ}});
        }
    }catch(...){release_gui_scratch(memory,state,sheet.scratch);sheet.scratch.clear();(void)abandon(8);throw;}
    const auto handle=allocate_gui_window();
    sheet.phase=callbacks.empty()?0:sheet_precreate;
    gui_.property_sheets.insert_or_assign(handle,std::move(sheet));
    if(!callbacks.empty()){start_callbacks(state,memory,std::move(callbacks),Continuation::GuiPropertySheet,handle);return std::nullopt;}
    return create_property_sheet_window(state,memory,handle);
}
}
