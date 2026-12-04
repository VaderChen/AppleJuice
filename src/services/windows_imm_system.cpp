// imm32 系統家族：IME 熱鍵、按鍵處理、Escape／設定、選單項目、IME 安裝與配置、軟鍵盤、
// Win3.1 相容入口（WINNLS／IMP／SendIMEMessageEx）及 user32／Cicero（TSF）內部入口。
// 引擎的輸入法是宿主原生輸入法（native_input_methods），沒有舊式 IME DLL，也不經 TSF；各入口依此模型回報實際狀態，
// 輸入內容、開關與轉換狀態沿用 windows_imm.cpp 的共用處理。
#include "service_callback_task.hpp"
#include "ansi_codepage.hpp"
#include "windows_locale_data.hpp"
#include "x64arm/windows_services.hpp"
#include "x64arm/windows_keyboard.hpp"
#include "x64arm/unicode.hpp"
#include <algorithm>
#include <cwctype>

namespace x64arm {
namespace {
constexpr std::uint32_t vk_processkey=0xe5;
// 含 NUL 的 Windows 字串，最多 capacity 個單位（含 NUL）；ANSI 版本依配置語言的碼頁編碼。
std::vector<std::uint8_t> imm_system_text(std::u16string_view text,bool wide,std::uint32_t page,std::size_t capacity){
    std::vector<std::uint8_t> bytes;
    if(wide){
        const auto count=std::min(text.size(),capacity-1);
        for(std::size_t i=0;i<count;++i){bytes.push_back(static_cast<std::uint8_t>(text[i]));bytes.push_back(static_cast<std::uint8_t>(text[i]>>8));}
        bytes.push_back(0);bytes.push_back(0);return bytes;
    }
    auto encoded=windows_nls_encode(text,page?page:1252,false,"?");
    if(encoded)bytes=std::move(encoded->bytes);
    if(bytes.size()>capacity-1)bytes.resize(capacity-1);
    bytes.push_back(0);return bytes;
}
std::string imm_system_narrow(const GuestMemory& memory,std::uint64_t at){
    std::string text;
    for(unsigned i=0;i<32768;++i){const auto c=memory.load(GuestAddress{at+i},8);if(!c)return text;text.push_back(static_cast<char>(c));}
    throw std::invalid_argument("IME 字串未結束");
}
bool same_file_name(std::u16string_view left,std::u16string_view right){
    const auto leaf=[](std::u16string_view text){const auto at=text.find_last_of(u"\\/");return at==text.npos?text:text.substr(at+1);};
    left=leaf(left);right=leaf(right);
    return left.size()==right.size() && std::equal(left.begin(),left.end(),right.begin(),[](char16_t a,char16_t b){
        const auto fold=[](char16_t c){return c>=u'A' && c<=u'Z'?static_cast<char16_t>(c+32):c;};return fold(a)==fold(b);});
}
}
std::span<const WindowsServiceDescriptor> imm_system_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        {"imm32.dll","ImmGetVirtualKey",1},{"imm32.dll","ImmProcessKey",5,0,0,0x14},{"imm32.dll","ImmTranslateMessage",4,0,0,0x2},
        {"imm32.dll","ImmGetHotKey",4,0,0,0x1},{"imm32.dll","ImmSimulateHotKey",2,0,0,0x2},
        {"imm32.dll","ImmEscapeA",4,0,0,0x4},{"imm32.dll","ImmEscapeW",4,0,0,0x4},
        {"imm32.dll","ImmConfigureIMEA",4,0,0,0x4},{"imm32.dll","ImmConfigureIMEW",4,0,0,0x4},
        {"imm32.dll","ImmGetImeMenuItemsA",6,0,0,0x26},{"imm32.dll","ImmGetImeMenuItemsW",6,0,0,0x26},
        {"imm32.dll","ImmInstallIMEA",2},{"imm32.dll","ImmInstallIMEW",2},
        {"imm32.dll","ImmLoadIME",1},{"imm32.dll","ImmActivateLayout",1},{"imm32.dll","ImmFreeLayout",1,0,0,0x1},
        {"imm32.dll","ImmCreateSoftKeyboard",4,0,0,0xd},{"imm32.dll","ImmShowSoftKeyboard",2,0,0,0x2},{"imm32.dll","ImmDestroySoftKeyboard",1},
        {"imm32.dll","ImmWINNLSEnableIME",2,0,0,0x2},{"imm32.dll","ImmWINNLSGetEnableStatus",1},{"imm32.dll","ImmWINNLSGetIMEHotkey",1},
        {"imm32.dll","ImmIMPGetIMEA",2},{"imm32.dll","ImmIMPGetIMEW",2},{"imm32.dll","ImmIMPQueryIMEA",1},{"imm32.dll","ImmIMPQueryIMEW",1},
        {"imm32.dll","ImmIMPSetIMEA",2},{"imm32.dll","ImmIMPSetIMEW",2},
        {"imm32.dll","ImmSendIMEMessageExA",2},{"imm32.dll","ImmSendIMEMessageExW",2},
        {"imm32.dll","ImmSendMessageToActiveDefImeWndW",3,0,0,0x1},{"imm32.dll","ImmSetActiveContextConsoleIME",2,0,0,0x2},
        {"imm32.dll","ImmSystemHandler",3},{"imm32.dll","ImmPenAuxInput",2},
        {"imm32.dll","ImmLockClientImc",1},{"imm32.dll","ImmUnlockClientImc",1},{"imm32.dll","ImmLockImeDpi",1},{"imm32.dll","ImmUnlockImeDpi",1},
        {"imm32.dll","ImmGetImeInfoEx",3,0,0,0x2},{"imm32.dll","ImmLoadLayout",2},{"imm32.dll","ImmPutImeMenuItemsIntoMappedFile",1},{"imm32.dll","ImmRegisterClient",2},
        {"imm32.dll","CtfImmIsCiceroStartedInThread",0},{"imm32.dll","CtfImmSetCiceroStartInThread",1,0,0,0x1},{"imm32.dll","CtfImmIsTextFrameServiceDisabled",0},
        {"imm32.dll","CtfImmIsGuidMapEnable",1},{"imm32.dll","CtfImmGetGuidAtom",3,0,0,0x2},{"imm32.dll","CtfImmTIMActivate",1},
        {"imm32.dll","CtfImmLastEnabledWndDestroy",1,0,0,0x1},{"imm32.dll","CtfImmSetAppCompatFlags",1,0,0,0x1},{"imm32.dll","CtfImmDispatchDefImeMessage",4,0,0,0x2},
        {"imm32.dll","CtfImmEnterCoInitCountSkipMode",0},{"imm32.dll","CtfImmLeaveCoInitCountSkipMode",0},{"imm32.dll","CtfImmCoUninitialize",0},
        {"imm32.dll","CtfImmHideToolbarWnd",0},{"imm32.dll","CtfImmRestoreToolbarWnd",1,0,0,0x1}};
    return table;
}
void WindowsServices::imm_load_hotkeys(GuestState& state,GuestMemory& memory){
    if(gui_.ime_hotkeys_loaded)return;
    gui_.ime_hotkeys_loaded=true;
    // user32 登入時依已安裝的輸入語言設定預設熱鍵（MOD_LEFT|MOD_RIGHT 表示左右修飾鍵皆可）。
    bool simplified=false,traditional=false,korean=false;
    for(const auto& method:native_input_methods()){
        const auto language=method.layout&0xffffU;
        if(language==0x0804 || language==0x1004)simplified=true;
        else if(language==0x0404 || language==0x0c04 || language==0x1404)traditional=true;
        else if((language&0x3ffU)==0x12)korean=true;
    }
    constexpr std::uint32_t both=0xc000;
    if(simplified){gui_.ime_hotkeys[0x10]={both|2,0x20,0};gui_.ime_hotkeys[0x11]={both|4,0x20,0};gui_.ime_hotkeys[0x12]={both|2,0xbe,0};}
    if(traditional){gui_.ime_hotkeys[0x70]={both|2,0x20,0};gui_.ime_hotkeys[0x71]={both|4,0x20,0};gui_.ime_hotkeys[0x72]={both|2,0xbe,0};}
    if(korean){gui_.ime_hotkeys[0x50]={0,0x15,0};gui_.ime_hotkeys[0x52]={0,0x19,0};}
    // 使用者設定：每個熱鍵一個八位十六進位子機碼，值為 Key Modifiers、Virtual Key、Target IME（皆 4 位元組）；虛擬鍵 0 表示取消。
    GuestScratch scratch(*this,memory,state);
    const auto path=scratch.text(u"Control Panel\\Input Method\\Hot Keys"),slot=scratch.allocate(x86_?4:8);
    if(!path || !slot)return;
    if(nested_service(state,memory,"advapi32.dll","RegOpenKeyExW",{0x80000001U,path,0,1,slot}))return;
    const auto handle=memory.load(GuestAddress{slot},x86_?32:64);
    if(const auto key=runtime_.registry.handles.find(handle);key!=runtime_.registry.handles.end()){
        const auto prefix=key->second.path+u"\\";
        for(auto it=runtime_.registry.keys.lower_bound(prefix);it!=runtime_.registry.keys.end() && it->first.starts_with(prefix);++it){
            const auto name=std::u16string_view(it->first).substr(prefix.size());
            if(name.size()!=8)continue;
            std::uint32_t id=0;bool valid=true;
            for(const auto c:name){id<<=4;if(c>=u'0' && c<=u'9')id|=static_cast<std::uint32_t>(c-u'0');else if(c>=u'a' && c<=u'f')id|=static_cast<std::uint32_t>(c-u'a'+10);else valid=false;}
            const auto value=[&](std::u16string_view field)->std::optional<std::uint32_t>{
                const auto found=it->second.find(std::u16string(field));
                if(found==it->second.end() || found->second.bytes.size()<4)return std::nullopt;
                std::uint32_t result=0;for(unsigned i=0;i<4;++i)result|=std::uint32_t{found->second.bytes[i]}<<(i*8);return result;
            };
            const auto modifiers=value(u"key modifiers"),virtual_key=value(u"virtual key");
            if(!valid || !modifiers || !virtual_key)continue;
            if(!*virtual_key)gui_.ime_hotkeys.erase(id);
            else gui_.ime_hotkeys[id]={*modifiers,*virtual_key,value(u"target ime").value_or(0)};
        }
    }
    (void)nested_service(state,memory,"advapi32.dll","RegCloseKey",{handle});
}
bool WindowsServices::imm_process_hotkey(GuestState& state,GuestMemory& memory,std::uint64_t hwnd,std::uint32_t id){
    imm_load_hotkeys(state,memory);
    if(id>=0x100 && id<=0x11f){
        // IME_HOTKEY_DSWITCH：切換到熱鍵指定的輸入配置。
        const auto found=gui_.ime_hotkeys.find(id);
        if(found==gui_.ime_hotkeys.end() || !found->second.layout)return false;
        return nested_service(state,memory,"user32.dll","ActivateKeyboardLayout",{found->second.layout,0})!=0;
    }
    const auto window=gui_.windows.find(hwnd);
    if(window==gui_.windows.end() || window->second.thread!=threads_.current)return false;
    const auto himc=imm_window_context(hwnd);
    if(!himc)return false;
    const auto& context=gui_.input_contexts.at(himc);
    std::uint32_t toggle=0;
    switch(id){
        // 輸入法開／關（簡中、繁中、日文）走共用的 ImmSetOpenStatus。
        case 0x10:case 0x70:case 0x30:return nested_service(state,memory,"imm32.dll","ImmSetOpenStatus",{himc,context.open?0U:1U})!=0;
        case 0x11:case 0x71:case 0x51:toggle=0x8;break;     // 全形／半形（IME_CMODE_FULLSHAPE）
        case 0x12:case 0x72:toggle=0x400;break;             // 符號（IME_CMODE_SYMBOL）
        case 0x50:toggle=0x1;break;                         // 韓文／英文（IME_CMODE_HANGUL）
        // 漢字轉換由 IME 的 ImeEscape（IME_ESC_HANJA_MODE）處理；宿主輸入法不經此入口。
        default:return false;
    }
    return nested_service(state,memory,"imm32.dll","ImmSetConversionStatus",{himc,context.conversion^toggle,context.sentence})!=0;
}
std::optional<std::uint32_t> WindowsServices::invoke_imm_system(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const auto symbol=service.symbol;std::uint64_t result=0;
    const auto d=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
    const auto fail=[&](std::uint32_t error){last_error_=error;result=0;};
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const bool wide=symbol.ends_with('W');
    const auto method_for=[&](std::uint64_t layout,bool files=false)->std::optional<NativeInputMethod>{
        for(auto& method:native_input_methods(files))if(method.layout==static_cast<std::uint32_t>(layout))return method;
        return std::nullopt;
    };
    const auto thread_layout=[&](std::uint64_t thread)->std::uint64_t{
        if(const auto layout=selected_keyboard_layout(thread))return layout;
        for(const auto& method:native_input_methods())if(method.current)return method.layout;
        return 0x04090409;
    };
    const auto japanese_or_korean=[&]{
        const auto primary=static_cast<std::uint32_t>(nested_service(state,memory,"kernel32.dll","GetSystemDefaultLCID",{}))&0x3ffU;
        return primary==0x11 || primary==0x12;
    };
    const auto read_text=[&](std::uint64_t pointer,bool unicode)->std::u16string{
        if(!pointer)return {};
        if(unicode)return read_utf16(memory,GuestAddress{pointer});
        const auto bytes=imm_system_narrow(memory,pointer);
        return windows_nls_decode(bytes,ansi_codepage_for_language(static_cast<std::uint16_t>(thread_layout(threads_.current))),false).value_or(utf8_to_utf16_lossy(bytes));
    };
    // IMEINFOEX：hkl、IMEINFO（7 個 DWORD）、wszUIClass[16]、初始轉換模式／開關、載入旗標、版本、說明[50]、檔名[80]、旗標。
    const auto fill_info=[&](std::uint64_t pointer,const NativeInputMethod& method){
        std::vector<std::uint8_t> bytes(unit+344+(x86_?0U:4U));
        const auto put=[&](std::size_t at,std::uint64_t value,unsigned size){for(unsigned i=0;i<size;++i)bytes[at+i]=static_cast<std::uint8_t>(value>>(i*8));};
        const auto text=[&](std::size_t at,std::u16string_view value,std::size_t capacity){const auto count=std::min(value.size(),capacity-1);for(std::size_t i=0;i<count;++i)put(at+i*2,value[i],2);};
        put(0,method.layout,unit);
        put(unit+4,0x00090000,4); // IME_PROP_AT_CARET | IME_PROP_UNICODE，與 ImmGetProperty(IGP_PROPERTY) 一致
        put(unit+20,1,4);         // SCS_CAP_COMPSTR
        put(unit+68,2,4);         // 宿主輸入法隨時可用（IMEF_LOADED）
        put(unit+76,0x00040000,4);// IMEVER_0400
        text(unit+80,method.description,50);text(unit+180,method.filename,80);
        memory.write(GuestAddress{pointer},bytes);
    };
    try{
        if(symbol=="ImmGetVirtualKey"){
            // 只有 IME 以 VK_PROCESSKEY 暫存、尚未經 ImmTranslateMessage 的按鍵才有原始虛擬鍵；
            // 宿主輸入法在原生端處理按鍵，不留下這類按鍵，依 Windows 契約回 VK_PROCESSKEY。
            result=vk_processkey;
        }else if(symbol=="ImmProcessKey"){
            // 熱鍵比對由呼叫端完成；宿主輸入法不經 ImeProcessKey，因此不會回報 IPHK_PROCESSBYIME。
            if(gui_.windows.contains(arg(0)) && d(4)!=UINT32_MAX && imm_process_hotkey(state,memory,arg(0),d(4)))result=1; // IPHK_HOTKEY
        }else if(symbol=="ImmTranslateMessage"){
            // 只有 ImmProcessKey 標記 IPHK_PROCESSBYIME 的按鍵需要由 IME 產生訊息；宿主輸入法沒有這類按鍵。
            const auto message=d(1);
            if(message!=0x100 && message!=0x101 && message!=0x104 && message!=0x105)fail(87);
        }else if(symbol=="ImmGetHotKey"){
            imm_load_hotkeys(state,memory);
            const auto found=gui_.ime_hotkeys.find(d(0));
            if(!arg(1) || !arg(2))fail(87);
            else if(found!=gui_.ime_hotkeys.end()){
                memory.check(GuestAddress{arg(1)},4,Access::Write);memory.check(GuestAddress{arg(2)},4,Access::Write);
                memory.store(GuestAddress{arg(1)},32,found->second.modifiers);memory.store(GuestAddress{arg(2)},32,found->second.key);
                if(arg(3))memory.store(GuestAddress{arg(3)},bits,found->second.layout);
                result=1;
            }
        }else if(symbol=="ImmSimulateHotKey"){
            if(!gui_.windows.contains(arg(0)) && !(d(1)>=0x100 && d(1)<=0x11f))fail(1400);
            else result=imm_process_hotkey(state,memory,arg(0),d(1));
        }else if(symbol.starts_with("ImmEscape")){
            const auto method=method_for(arg(0));
            const auto page=ansi_codepage_for_language(static_cast<std::uint16_t>(arg(0)));
            if(method)switch(d(2)){
                case 0x3: // IME_ESC_QUERY_SUPPORT
                    if(!arg(3))fail(87);
                    else {const auto query=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(3)},32));result=query==0x3 || query==0x1006 || query==0x1007;}
                    break;
                case 0x1006: // IME_ESC_IME_NAME：最多 64 個字元（含 NUL）
                    if(!arg(3))fail(87);
                    else {memory.write(GuestAddress{arg(3)},imm_system_text(method->description,wide,page,64));result=1;}
                    break;
                case 0x1007: // IME_ESC_SYNC_HOTKEY：重新讀取熱鍵設定
                    gui_.ime_hotkeys.clear();gui_.ime_hotkeys_loaded=false;imm_load_hotkeys(state,memory);result=1;
                    break;
                // 其餘 escape（EUDC 字典、序列轉換、說明檔、漢字模式與 IME 私有功能）宿主輸入法不提供。
                default:break;
            }
        }else if(symbol.starts_with("ImmConfigureIME")){
            const auto method=method_for(arg(0));
            if(arg(1) && !gui_.windows.contains(arg(1)))fail(1400);
            else if(method)switch(d(2)){
                case 1: // IME_CONFIG_GENERAL：開啟宿主鍵盤／輸入法設定
                    if(open_keyboard_settings())fail(1155);else result=1;
                    break;
                case 2:{ // IME_CONFIG_REGISTERWORD：REGISTERWORD{讀音,詞}，以共用詞庫登錄（等同 IME 詞語登錄對話方塊確認）
                    if(!arg(3)){fail(87);break;}
                    const auto reading=memory.load(GuestAddress{arg(3)},bits),word=memory.load(GuestAddress{arg(3)+unit},bits);
                    if(!word){fail(87);break;}
                    start_callbacks(state,memory,{{resolve("imm32.dll",wide?"ImmRegisterWordW":"ImmRegisterWordA").value,{arg(0),reading,1,word}}},Continuation::ReturnCallback);
                    return std::nullopt;
                }
                case 3: // IME_CONFIG_SELECTDICTIONARY：宿主輸入法沒有可選的字典檔
                    fail(50);break;
                default:fail(87);break;
            }
        }else if(symbol.starts_with("ImmGetImeMenuItems")){
            const auto context=gui_.input_contexts.find(arg(0));
            if(context==gui_.input_contexts.end() || context->second.thread!=threads_.current)fail(6);
            else if(d(1)&~1U)fail(87);
            // 宿主輸入法的選單由系統輸入選單提供，沒有透過 IMM 公開的 IMEMENUITEMINFO 項目。
        }else if(symbol.starts_with("ImmInstallIME")){
            const auto file=read_text(arg(0),wide);
            if(file.empty())fail(87);
            else {
                const auto full=file.find_first_of(u"\\/:")==file.npos?u"C:\\Windows\\System32\\"+file:file;
                GuestScratch scratch(*this,memory,state);const auto path=scratch.text(full);
                if(!path)fail(8);
                else if(static_cast<std::uint32_t>(nested_service(state,memory,"kernel32.dll","GetFileAttributesW",{path}))==UINT32_MAX)fail(2);
                // 引擎只承接宿主原生輸入法，不載入客體 IME DLL（ImeInquire／ImeProcessKey 介面），因此不登錄新的 IME 配置。
                else fail(50);
            }
        }else if(symbol=="ImmLoadIME"){
            result=method_for(arg(0)).has_value();
        }else if(symbol=="ImmActivateLayout"){
            result=nested_service(state,memory,"user32.dll","ActivateKeyboardLayout",{arg(0),0})!=0;
        }else if(symbol=="ImmFreeLayout"){
            // 沒有已載入的 IME DLL 需要卸載。
            result=1;
        }else if(symbol=="ImmCreateSoftKeyboard"){
            const auto type=d(0);const auto owner=arg(1);
            if(type!=1 && type!=2)fail(87);
            else if(owner && !gui_.windows.contains(owner))fail(1400);
            else if(gui_.windows.size()>=4096)fail(8);
            else {
                // T1（英數）與 C1（中文）軟鍵盤：隱藏的彈出視窗，由 ImmShowSoftKeyboard 顯示。
                static constexpr std::array<std::u16string_view,4> rows{u"`1234567890-=",u"qwertyuiop[]\\",u"asdfghjkl;'",u"zxcvbnm,./"};
                constexpr std::int32_t key=24,gap=2,margin=4;
                GuiWindow window;window.thread=threads_.current;window.owner=owner;window.builtin=true;
                window.class_name=type==1?u"SoftKBDClsT1":u"SoftKBDClsC1";window.control_class=u"static";
                window.procedure=stock_gui_proc(u"static",true);window.class_atom=gui_class_record(u"static")->atom;
                window.style=0x80800000U;window.ex_style=0x00000088U; // WS_POPUP|WS_BORDER；WS_EX_TOPMOST|WS_EX_TOOLWINDOW
                window.x=static_cast<std::int32_t>(d(2));window.y=static_cast<std::int32_t>(d(3));
                window.width=static_cast<std::uint32_t>(margin*2+14*(key+gap));window.height=static_cast<std::uint32_t>(margin*2+5*(key+gap));
                GuiDraw background;background.kind=GuiDraw::Kind::Fill;background.right=static_cast<std::int32_t>(window.width);background.bottom=static_cast<std::int32_t>(window.height);background.color=0xc0c0c0;
                window.drawing.push_back(background);
                const auto add_key=[&](std::int32_t x,std::int32_t y,std::int32_t width,std::u16string label){
                    GuiDraw frame;frame.kind=GuiDraw::Kind::Rectangle;frame.x=x;frame.y=y;frame.right=x+width;frame.bottom=y+key;frame.color=0x808080;window.drawing.push_back(frame);
                    GuiDraw text;text.kind=GuiDraw::Kind::Text;text.x=x+4;text.y=y+4;text.color=0;text.text=std::move(label);window.drawing.push_back(std::move(text));
                };
                for(std::size_t row=0;row<rows.size();++row){
                    auto x=margin+static_cast<std::int32_t>(row)*(key/2);const auto y=margin+static_cast<std::int32_t>(row)*(key+gap);
                    for(const auto c:rows[row]){add_key(x,y,key,std::u16string(1,c));x+=key+gap;}
                }
                add_key(margin+4*(key+gap),margin+4*(key+gap),6*(key+gap)-gap,u"Space");
                result=allocate_gui_window();gui_.windows.emplace(result,std::move(window));publish_gui_window(result);
                if(native_gui_)native_gui_->create(result,gui_.windows.at(result));
            }
        }else if(symbol=="ImmShowSoftKeyboard" || symbol=="ImmDestroySoftKeyboard"){
            if(!gui_.windows.contains(arg(0)))fail(1400);
            else {
                const bool show=symbol=="ImmShowSoftKeyboard";
                start_callbacks(state,memory,{{resolve("user32.dll",show?"ShowWindow":"DestroyWindow").value,show?std::vector<std::uint64_t>{arg(0),d(1)}:std::vector<std::uint64_t>{arg(0)}}},Continuation::ReturnCallback);
                return std::nullopt;
            }
        }else if(symbol=="ImmWINNLSEnableIME" || symbol=="ImmWINNLSGetEnableStatus"){
            // Win3.1 WINNLS 相容入口只在日文與韓文系統提供。停用的是執行緒的預設輸入內容（CLIENTIMC_DISABLEIME）。
            if(!japanese_or_korean())fail(120);
            else {
                const auto window=gui_.windows.find(arg(0));
                const auto thread=window==gui_.windows.end()?threads_.current:window->second.thread;
                const auto found=gui_.input_defaults.find(thread);
                const bool enabled=found==gui_.input_defaults.end() || !gui_.input_contexts.contains(found->second) || !gui_.input_contexts.at(found->second).winnls_disabled;
                if(symbol=="ImmWINNLSGetEnableStatus")result=window!=gui_.windows.end() && enabled;
                else {
                    result=enabled;
                    const auto handle=window!=gui_.windows.end()?imm_window_context(arg(0)):found!=gui_.input_defaults.end()?found->second:0;
                    if(handle && gui_.input_contexts.contains(handle))gui_.input_contexts.at(handle).winnls_disabled=!arg(1);
                }
            }
        }else if(symbol=="ImmWINNLSGetIMEHotkey"){
            // Windows NT 起 WINNLS 熱鍵改由 IME 熱鍵（ImmGetHotKey）管理，此入口固定回 0。
            result=0;
        }else if(symbol.starts_with("ImmIMP")){
            // IMEPRO：hWnd、DATETIME InstDate（6 個 WORD）、wVersion、szDescription[50]、szName[80]、szOptions[30]。
            const bool unicode=wide;const unsigned cs=unicode?2U:1U;
            const auto description=unit+16,name=description+50*cs,options=name+80*cs,size=options+30*cs;
            const auto pointer=symbol.starts_with("ImmIMPQueryIME")?arg(0):arg(1);
            const auto fill=[&](const NativeInputMethod& method,std::uint64_t hwnd){
                std::vector<std::uint8_t> bytes(size);
                for(unsigned i=0;i<unit;++i)bytes[i]=static_cast<std::uint8_t>(hwnd>>(i*8));
                bytes[unit+12]=0;bytes[unit+13]=0x04; // wVersion 0x0400
                const auto page=ansi_codepage_for_language(static_cast<std::uint16_t>(method.layout));
                const auto put=[&](std::size_t at,std::u16string_view text,std::size_t capacity){const auto value=imm_system_text(text,unicode,page,capacity);std::copy(value.begin(),value.end(),bytes.begin()+static_cast<std::ptrdiff_t>(at));};
                put(description,method.description,50);put(name,method.filename,80);
                memory.write(GuestAddress{pointer},bytes);
            };
            if(!japanese_or_korean())fail(120);
            else if(!pointer)fail(87);
            else if(symbol.starts_with("ImmIMPGetIME")){
                const auto window=gui_.windows.find(arg(0));
                if(arg(0) && window==gui_.windows.end())fail(1400);
                else if(const auto method=method_for(thread_layout(window==gui_.windows.end()?threads_.current:window->second.thread),true)){fill(*method,arg(0));result=1;}
            }else {
                const auto requested=read_text(pointer+name,unicode);
                const auto methods=native_input_methods(true);
                const auto method=std::find_if(methods.begin(),methods.end(),[&](const auto& item){return requested.empty()?!item.filename.empty():same_file_name(item.filename,requested);});
                if(symbol.starts_with("ImmIMPQueryIME")){
                    if(method!=methods.end()){fill(*method,memory.load(GuestAddress{pointer},bits));result=1;}
                }else if(requested.empty())result=nested_service(state,memory,"user32.dll","ActivateKeyboardLayout",{0x04090409U,0})!=0; // 空名稱切回非 IME 配置
                else if(method!=methods.end())result=nested_service(state,memory,"user32.dll","ActivateKeyboardLayout",{method->layout,0})!=0;
            }
        }else if(symbol.starts_with("ImmSendIMEMessageEx")){
            // Win3.1 SendIMEMessageEx：lParam 為 IMESTRUCT 的 HGLOBAL；失敗時 IMESTRUCT.wParam 填 IME_RS_* 錯誤碼。
            if(!japanese_or_korean()){fail(120);}
            else if(const auto ime=nested_service(state,memory,"kernel32.dll","GlobalLock",{arg(1)});!ime)fail(6);
            else {
                const auto parameter=ime+unit,count=ime+unit*2;
                const auto function=static_cast<std::uint32_t>(memory.load(GuestAddress{ime},32));
                const auto handle=gui_.windows.contains(arg(0))?imm_window_context(arg(0)):0;
                const auto error=[&](std::uint32_t code){memory.store(GuestAddress{parameter},bits,code);result=0;};
                if(!handle)error(2); // IME_RS_NOIME
                else {
                    const auto& context=gui_.input_contexts.at(handle);
                    switch(function){
                        case 0x3:{const auto query=memory.load(GuestAddress{parameter},bits);result=query==0x3 || query==0x4 || query==0x5 || query==0x7;break;} // IME_GETIMECAPS
                        case 0x4:{const bool previous=context.open;(void)nested_service(state,memory,"imm32.dll","ImmSetOpenStatus",{handle,memory.load(GuestAddress{parameter},bits)?1U:0U});result=previous;break;} // IME_SETOPEN：回傳先前狀態
                        case 0x5:result=context.open;memory.store(GuestAddress{count},32,static_cast<std::uint32_t>(context.data.text.size()));break; // IME_GETOPEN
                        case 0x7:result=0x0a;break; // IME_GETVERSION：IMEVER_31
                        default:error(0x11);break;  // IME_RS_INVALID
                    }
                }
                (void)nested_service(state,memory,"kernel32.dll","GlobalUnlock",{arg(1)});
            }
        }else if(symbol=="ImmSendMessageToActiveDefImeWndW"){
            // 只轉送 WM_COPYDATA 給 wParam 視窗所屬執行緒的預設 IME 視窗。
            const auto window=gui_.windows.find(arg(1));
            if(d(0)==0x4a && window!=gui_.windows.end())
                if(const auto ime=gui_.input_windows.find(window->second.thread);ime!=gui_.input_windows.end() && gui_.windows.contains(ime->second)){
                    start_callbacks(state,memory,{{resolve("user32.dll","SendMessageW").value,{ime->second,arg(0),arg(1),arg(2)}}},Continuation::ReturnCallback);
                    return std::nullopt;
                }
        }else if(symbol=="ImmSetActiveContextConsoleIME"){
            const auto handle=gui_.windows.contains(arg(0))?imm_window_context(arg(0)):0;
            if(handle){
                start_callbacks(state,memory,{{resolve("imm32.dll","ImmSetActiveContext").value,{arg(0),handle,d(1)}}},Continuation::ReturnCallback);
                return std::nullopt;
            }
        }else if(symbol=="ImmSystemHandler"){
            // WM_IME_SYSTEM：IMS_COMPLETECOMPSTR 完成組字；其餘系統通知由宿主輸入法處理，回傳 0。
            if(arg(1)==0x20)(void)nested_service(state,memory,"imm32.dll","ImmNotifyIME",{arg(0),0x15,1,0});
        }else if(symbol=="ImmPenAuxInput"){
            // 筆輸入輔助資料只交給支援的舊式 IME；宿主輸入法不接受。
            fail(120);
        }else if(symbol=="ImmLockClientImc" || symbol=="ImmUnlockClientImc"){
            // CLIENTIMC：hInputContext、cLockObj、dwFlags、dwCompatFlags、CRITICAL_SECTION、uCodePage、hKL、保留欄位。
            const unsigned locks=unit,flags=unit+4,section=x86_?16U:24U,page=x86_?40U:64U,layout=x86_?44U:72U,size=x86_?52U:88U;
            if(symbol=="ImmLockClientImc"){
                const auto found=gui_.input_contexts.find(arg(0));
                if(found!=gui_.input_contexts.end()){
                    auto& context=found->second;
                    if(!context.client){
                        context.client=allocate_heap(memory,size);
                        if(!context.client)throw std::bad_alloc{};
                        memory.write(GuestAddress{context.client},std::vector<std::uint8_t>(size));
                        (void)nested_service(state,memory,"kernel32.dll","InitializeCriticalSection",{context.client+section});
                    }
                    auto& client=gui_.input_contexts.at(arg(0));
                    ++client.client_locks;
                    const auto hkl=thread_layout(client.thread);
                    memory.store(GuestAddress{client.client},bits,client.storage);
                    memory.store(GuestAddress{client.client+locks},32,client.client_locks);
                    memory.store(GuestAddress{client.client+flags},32,client.winnls_disabled?0x2U:0U); // CLIENTIMC_DISABLEIME
                    memory.store(GuestAddress{client.client+page},32,ansi_codepage_for_language(static_cast<std::uint16_t>(hkl)));
                    memory.store(GuestAddress{client.client+layout},bits,hkl);
                    result=client.client;
                }
            }else if(arg(0))for(auto& [handle,context]:gui_.input_contexts){
                (void)handle;
                if(context.client!=arg(0) || !context.client_locks)continue;
                --context.client_locks;memory.store(GuestAddress{context.client+locks},32,context.client_locks);break;
            }
        }else if(symbol=="ImmLockImeDpi" || symbol=="ImmUnlockImeDpi"){
            // IMEDPI 描述已載入的 IME DLL 與其入口；宿主輸入法沒有 IME DLL，任何配置都沒有 IMEDPI。
            result=0;
        }else if(symbol=="ImmGetImeInfoEx" || symbol=="ImmLoadLayout"){
            const auto output=symbol=="ImmLoadLayout"?arg(1):arg(0);
            std::optional<NativeInputMethod> method;
            if(!output)fail(87);
            else if(symbol=="ImmLoadLayout")method=method_for(arg(0),true);
            else switch(d(1)){
                case 0:case 1: // ImeInfoExKeyboardLayout／ImeInfoExKeyboardLayoutTFS：搜尋鍵為 HKL 指標
                    if(arg(2))method=method_for(memory.load(GuestAddress{arg(2)},bits),true);
                    break;
                case 3:{ // ImeInfoExImeFileName：搜尋鍵為檔名
                    const auto name=read_text(arg(2),true);
                    for(auto& item:native_input_methods(true))if(!name.empty() && same_file_name(item.filename,name)){method=item;break;}
                    break;
                }
                default:break; // ImeInfoExImeWindow 搜尋 IME UI 類別；宿主輸入法沒有 UI 類別
            }
            if(method){fill_info(output,*method);result=1;}
        }else if(symbol=="ImmPutImeMenuItemsIntoMappedFile"){
            // 宿主輸入法沒有 IMM 選單項目可放入共用對映檔。
            result=0;
        }else if(symbol=="ImmRegisterClient"){
            // user32 交付共用控制代碼表；引擎的 IMM 直接使用程序內視窗狀態，不需要額外對映。
            result=1;
        }else if(symbol=="CtfImmIsCiceroStartedInThread")result=gui_.ctf_started_threads.contains(threads_.current);
        else if(symbol=="CtfImmSetCiceroStartInThread"){if(arg(0))gui_.ctf_started_threads.insert(threads_.current);else gui_.ctf_started_threads.erase(threads_.current);}
        else if(symbol=="CtfImmIsTextFrameServiceDisabled")result=gui_.tsf_disabled_process || gui_.tsf_disabled_threads.contains(threads_.current);
        // 引擎不經 Cicero（CtfImmIsCiceroEnabled 回 FALSE）：GUID 對映不可用，TIM 啟用與視窗通知沒有可做的工作。
        else if(symbol=="CtfImmIsGuidMapEnable" || symbol=="CtfImmDispatchDefImeMessage" || symbol=="CtfImmHideToolbarWnd")result=0;
        else if(symbol=="CtfImmGetGuidAtom"){if(arg(2))memory.store(GuestAddress{arg(2)},32,0);result=0x80004005U;}
        else if(symbol=="CtfImmTIMActivate" || symbol=="CtfImmLastEnabledWndDestroy")result=0;
        else if(symbol=="CtfImmSetAppCompatFlags")gui_.ctf_compat_flags=d(0);
        else if(symbol=="CtfImmEnterCoInitCountSkipMode")++gui_.ctf_coinit_skip[threads_.current];
        else if(symbol=="CtfImmLeaveCoInitCountSkipMode"){
            const auto found=gui_.ctf_coinit_skip.find(threads_.current);
            if(found!=gui_.ctf_coinit_skip.end()){result=1;if(!--found->second)gui_.ctf_coinit_skip.erase(found);}
        }
        // TSF 從未為此執行緒初始化 COM，也沒有語言列工具列可還原。
        else if(symbol=="CtfImmCoUninitialize" || symbol=="CtfImmRestoreToolbarWnd")result=0;
    }catch(const std::bad_alloc&){fail(8);}catch(const std::invalid_argument&){fail(87);}
    arg.return_to(state,result);return std::nullopt;
}
}
