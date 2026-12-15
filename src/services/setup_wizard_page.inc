// SetupDiGetWizardPage(DeviceInfoSet, DeviceInfoData, SP_INSTALLWIZARD_DATA*, PageType, Flags)：類別安裝程式把「選取裝置」頁
// （SPWPT_SELECTDEVICE＝1）加入自己的安裝精靈。頁面以記憶體內對話方塊範本建立：清單列出驅動程式清單（先類別清單，空的時改用相容清單）的
// 「製造商：描述」，按「下一步」（PSN_WIZNEXT）時以 SetupDiSetSelectedDriverW 選取該驅動程式；沒有選取時留在本頁。
// SPWP_USE_DEVINFO_DATA（1）使用 DeviceInfoData 指定的元素，否則為整個集合。範本、標題與 PROPSHEETPAGEW 放在程序堆積，
// 頁面釋放（PSPCB_RELEASE）時一併釋放。
// 限制：沒有「從磁片安裝」與「只顯示相容硬體」切換；文字為引擎介面語言。
if(service.family=="internal-setup-wizard" || name=="SetupDiGetWizardPage"){
    constexpr std::uint32_t list_id=1000;
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    if(service.family=="internal-setup-wizard" && name=="PageCallback"){
        // (hwnd, uMsg, PROPSHEETPAGEW*)：PSPCB_RELEASE（1）釋放頁面資源；PSPCB_ADDREF（0）／CREATE（2）回非零允許建立。
        if(static_cast<std::uint32_t>(arg(1))!=1)return finish(1);
        const auto id=arg(2)?memory.load(GuestAddress{arg(2)+8U+5U*unit},bits):0;
        if(const auto found=setup_wizard_pages_.find(id);found!=setup_wizard_pages_.end()){
            const auto blocks=found->second.blocks;setup_wizard_pages_.erase(found);
            for(const auto block:blocks)if(block)(void)free_heap(memory,block,state);
        }
        return finish(0);
    }
    if(service.family=="internal-setup-wizard"){
        // PageProc(hwnd, message, wParam, lParam)：WM_INITDIALOG 填入清單、WM_NOTIFY 處理 PSN_SETACTIVE／PSN_WIZNEXT、WM_DESTROY 解除視窗。
        const auto message=static_cast<std::uint32_t>(arg(1));
        if(message==2){for(auto& [id,page]:setup_wizard_pages_)if(page.window==arg(0))page.window=0;return finish(0);}
        if(message==0x4e){
            if(!arg(3))return finish(0);
            const auto code=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(3)+2U*unit},32));
            if(code!=0xffffff38U && code!=0xffffff32U)return finish(0); // PSN_SETACTIVE／PSN_WIZNEXT
        }else if(message!=0x110)return finish(0);
        return nested_continuation(state,memory,"SetupWizardPage",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
            const auto window=call(0);const auto message=static_cast<std::uint32_t>(call(1));
            const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
            const auto api=[&](std::string_view dll,std::string_view symbol){return resolve(dll,symbol).value;};
            const auto set_result=[&](std::int64_t value)->service_callback::Task<std::uint32_t>{ // DWLP_MSGRESULT（索引 0）
                (void)co_await service_callback::call(api("user32.dll",x86_?"SetWindowLongW":"SetWindowLongPtrW"),{window,0,static_cast<std::uint64_t>(value)});co_return 0;};
            const auto page_of=[&]()->std::pair<std::uint64_t,SetupWizardPage*>{
                for(auto& [id,page]:setup_wizard_pages_)if(page.window==window)return {id,&page};return {0,nullptr};};
            // SP_DRVINFO_DATA_V2_W：Description 在 8+unit、MfgName 再後 512 位元組（x86 1564／x64 1568 位元組）。
            const unsigned info_size=x86_?1564U:1568U;
            GuestScratch scratch(*this,m,s);const auto info=scratch.allocate(info_size);
            const auto element_at=[&](const SetupWizardPage& page)->std::uint64_t{
                if(page.element.empty())return 0;const auto at=scratch.allocate(page.element.size());if(at)m.write(GuestAddress{at},page.element);return at;};
            const auto enumerate=[&](std::uint64_t set,std::uint64_t element,std::uint32_t type,std::uint32_t index)->service_callback::Task<bool>{
                m.fill(GuestAddress{info},0,info_size);m.store(GuestAddress{info},32,info_size);
                co_return (co_await service_callback::call(api("setupapi.dll","SetupDiEnumDriverInfoW"),{set,element,type,index,info}))!=0;};
            if(!info)co_return finish(message==0x110?1:0);
            if(message==0x110){
                // WM_INITDIALOG：lParam 為 PROPSHEETPAGEW 複本，其 lParam（8+5*unit）是頁面代碼。
                const auto id=call(3)?m.load(GuestAddress{call(3)+8U+5U*unit},bits):0;
                const auto found=setup_wizard_pages_.find(id);if(found==setup_wizard_pages_.end())co_return finish(1);
                found->second.window=window;const auto set=found->second.set;const auto element=element_at(found->second);
                std::uint32_t chosen=1,count=0;
                for(const std::uint32_t type:{1U,2U}){ // SPDIT_CLASSDRIVER、SPDIT_COMPATDRIVER
                    (void)co_await service_callback::call(api("setupapi.dll","SetupDiBuildDriverInfoList"),{set,element,type});
                    for(std::uint32_t index=0;index<4096;++index){
                        if(!(co_await enumerate(set,element,type,index)))break;
                        const auto description=read_utf16(m,GuestAddress{info+8U+unit},255),maker=read_utf16(m,GuestAddress{info+8U+unit+512U},255);
                        const auto text=scratch.text(maker.empty()?description:maker+u"："+description);if(!text)break;
                        (void)co_await service_callback::call(api("user32.dll","SendDlgItemMessageW"),{window,list_id,0x180,0,text}); // LB_ADDSTRING
                        ++count;
                    }
                    if(count){chosen=type;break;}
                }
                if(const auto again=setup_wizard_pages_.find(id);again!=setup_wizard_pages_.end())again->second.list_type=chosen;
                if(count)(void)co_await service_callback::call(api("user32.dll","SendDlgItemMessageW"),{window,list_id,0x186,0,0}); // LB_SETCURSEL
                co_return finish(1);
            }
            const auto code=static_cast<std::uint32_t>(m.load(GuestAddress{call(3)+2U*unit},32));
            if(code==0xffffff38U){
                // PSN_SETACTIVE：PSM_SETWIZBUTTONS（PSWIZB_BACK｜PSWIZB_NEXT）。
                auto parent=co_await service_callback::call_value(api("user32.dll","GetParent"),{window});if(x86_)parent&=UINT32_MAX;
                if(parent)(void)co_await service_callback::call(api("user32.dll","SendMessageW"),{parent,0x470,0,3});
                (void)co_await set_result(0);co_return finish(1);
            }
            // PSN_WIZNEXT：選取的清單項目 → SetupDiSetSelectedDriverW；沒有選取或選取失敗時回 -1 留在本頁。
            const auto found=page_of();if(!found.second){(void)co_await set_result(0);co_return finish(1);}
            const auto id=found.first;const auto set=found.second->set,type=std::uint64_t{found.second->list_type};const auto element=element_at(*found.second);
            const auto selected=static_cast<std::int32_t>(co_await service_callback::call(api("user32.dll","SendDlgItemMessageW"),{window,list_id,0x188,0,0})); // LB_GETCURSEL
            bool ok=selected>=0 && setup_wizard_pages_.contains(id);
            if(ok)ok=co_await enumerate(set,element,static_cast<std::uint32_t>(type),static_cast<std::uint32_t>(selected));
            if(ok)ok=(co_await service_callback::call(api("setupapi.dll","SetupDiSetSelectedDriverW"),{set,element,info}))!=0;
            if(ok && element){
                // 呼叫端的 SP_DEVINFO_DATA 可能被 SetupDiSetSelectedDriverW 更新（DevInst 不變）；回寫頁面保存的複本。
                if(const auto again=setup_wizard_pages_.find(id);again!=setup_wizard_pages_.end())m.read(GuestAddress{element},std::span<std::uint8_t>(again->second.element));
            }
            if(!ok)(void)co_await service_callback::call(api("user32.dll","MessageBeep"),{0});
            (void)co_await set_result(ok?0:-1);co_return finish(1);
        });
    }
    // SetupDiGetWizardPage 本體。
    const auto failed=[&](std::uint32_t error){last_error_=error;return finish(0);};
    if(!device_configuration_ || !device_configuration_->sets.contains(arg(0)))return failed(6);
    const auto type=static_cast<std::uint32_t>(arg(3)),flags=static_cast<std::uint32_t>(arg(4));
    if(flags&~1U)return failed(1004);           // ERROR_INVALID_FLAGS
    if(type!=1)return failed(87);               // 只有 SPWPT_SELECTDEVICE
    if(!arg(2))return failed(87);
    if(memory.load(GuestAddress{arg(2)},32)!=8U)return failed(1784); // SP_CLASSINSTALL_HEADER.cbSize
    std::vector<std::uint8_t> element;
    if(flags&1U){
        const unsigned element_size=x86_?28U:32U;if(!arg(1))return failed(87);
        if(memory.load(GuestAddress{arg(1)},32)!=element_size)return failed(1784);
        element.resize(element_size);memory.read(GuestAddress{arg(1)},std::span<std::uint8_t>(element));
    }
    if(setup_wizard_pages_.size()>=256)return failed(8);
    const auto id=next_setup_wizard_page_++;
    {SetupWizardPage page;page.set=arg(0);page.element=std::move(element);setup_wizard_pages_.emplace(id,std::move(page));}
    return nested_continuation(state,memory,"SetupDiGetWizardPage",[this,service,id](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
        const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
        std::vector<std::uint64_t> blocks;
        const auto release=[&](std::uint32_t error){
            for(const auto block:blocks)if(block)(void)free_heap(m,block,s);setup_wizard_pages_.erase(id);last_error_=error;return finish(0);};
        const auto heap=[&](const std::vector<std::uint8_t>& bytes)->std::uint64_t{
            const auto at=allocate_heap(m,bytes.size());if(!at)throw std::bad_alloc();blocks.push_back(at);m.write(GuestAddress{at},bytes);return at;};
        std::uint64_t page_at=0;
        try{
            std::vector<std::uint8_t> items;unsigned count=0;
            const auto put=[](std::vector<std::uint8_t>& out,std::uint32_t value,unsigned size){for(unsigned i=0;i<size;++i)out.push_back(static_cast<std::uint8_t>(value>>(8*i)));};
            const auto string=[&](std::vector<std::uint8_t>& out,std::u16string_view value){for(const auto c:value)put(out,c,2);put(out,0,2);};
            const auto item=[&](std::uint32_t control,unsigned cls,std::u16string_view label,unsigned x,unsigned y,unsigned w,unsigned h,std::uint32_t style){
                while(items.size()%4)items.push_back(0);put(items,0x50000000U|style,4);put(items,0,4);put(items,x,2);put(items,y,2);put(items,w,2);put(items,h,2);
                put(items,control,2);put(items,0xffff,2);put(items,cls,2);string(items,label);put(items,0,2);++count;};
            item(0xffff,0x82,u"選取要為這個裝置安裝的驅動程式（製造商：型號），然後按「下一步」。",7,4,303,18,0x80U); // SS_NOPREFIX
            item(list_id,0x83,u"",7,26,303,112,0x00a10101U); // WS_BORDER｜WS_VSCROLL｜WS_TABSTOP｜LBS_NOTIFY｜LBS_NOINTEGRALHEIGHT
            std::vector<std::uint8_t> templ;put(templ,0x40c00040U,4);put(templ,0,4);put(templ,count,2);put(templ,0,2);put(templ,0,2);put(templ,317,2);put(templ,143,2);
            put(templ,0,2);put(templ,0,2);string(templ,u"選取裝置驅動程式");put(templ,9,2);string(templ,u"Segoe UI");
            while(templ.size()%4)templ.push_back(0);templ.insert(templ.end(),items.begin(),items.end());
            const auto resource=heap(templ);
            std::vector<std::uint8_t> title;string(title,u"選取裝置驅動程式");const auto title_at=heap(title);
            // PROPSHEETPAGEW（V1）：PSP_DLGINDIRECT｜PSP_USETITLE｜PSP_USECALLBACK；pfnDlgProc 8+4*unit、lParam 8+5*unit、pfnCallback 8+6*unit。
            const unsigned page_size=x86_?40U:72U;page_at=heap(std::vector<std::uint8_t>(page_size,0));
            m.store(GuestAddress{page_at},32,page_size);m.store(GuestAddress{page_at+4},32,0x89U);
            m.store(GuestAddress{page_at+8U+unit},bits,resource);m.store(GuestAddress{page_at+8U+3U*unit},bits,title_at);
            m.store(GuestAddress{page_at+8U+4U*unit},bits,resolve("internal-setup-wizard","PageProc").value);
            m.store(GuestAddress{page_at+8U+5U*unit},bits,id);
            m.store(GuestAddress{page_at+8U+6U*unit},bits,resolve("internal-setup-wizard","PageCallback").value);
        }catch(const std::bad_alloc&){co_return release(8);}catch(const MemoryFault&){co_return release(8);}
        if(const auto found=setup_wizard_pages_.find(id);found!=setup_wizard_pages_.end())found->second.blocks=blocks;else co_return release(8);
        auto handle=co_await service_callback::call_value(resolve("comctl32.dll","CreatePropertySheetPageW").value,{page_at});if(x86_)handle&=UINT32_MAX;
        if(!handle){
            // 建立失敗時 comctl32 不會送 PSPCB_RELEASE；資源由此釋放（頁面紀錄可能已被回呼移除）。
            if(setup_wizard_pages_.contains(id))co_return release(8);
            last_error_=8;co_return finish(0);
        }
        last_error_=0;co_return finish(handle);
    });
}
