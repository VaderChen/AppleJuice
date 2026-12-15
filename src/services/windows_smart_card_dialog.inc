// scarddlg.dll：SCardUIDlgSelectCardA/W（OPENCARDNAME_EX＋OPENCARD_SEARCH_CRITERIA）與舊式 GetOpenCardNameA/W（OPENCARDNAME；
// 現行文件說明其呼叫對應到 SCardUIDlgSelectCard，兩者共用同一流程）。由 windows_smart_card.cpp 的 invoke_smart_card 引入。
// 搜尋、連線與檢查全部經由 winscard 的既有服務（SCardListReadersW、SCardGetStatusChangeW、SCardListCardsW、SCardConnectW、
// SCardDisconnect）與呼叫端回呼完成；選取介面沿用 cryptui 的清單選擇對話框（start_selection_dialog）。
// 流程：
// 1. 讀卡機群組（NULL 時為 SCard$DefaultReaders）中已插卡（PRESENT 且非 MUTE／UNAVAILABLE）的讀卡機，以 ATR 與介面 GUID 查卡片資料庫；
//    有指定卡片名稱時須有相符名稱（不分大小寫），只指定介面時資料庫須有支援的卡片，都未指定時任何卡片皆可。
// 2. 有 lpfnCheck 時逐張連線檢查：搜尋條件的 lpfnConnect，否則內部 SCardConnect（dwShareMode／dwPreferredProtocols，0 時為 SHARED／T0|T1）；
//    檢查回 FALSE 的卡片以 lpfnDisconnect（沒有時 SCardDisconnect(LEAVE)）中斷並排除。
// 3. SC_DLG_NO_UI 取第一張（沒有時 SCARD_E_NO_SMARTCARD）；SC_DLG_MINIMAL_UI 只有一張時直接採用；其他情況顯示清單，取消回 SCARD_W_CANCELLED_BY_USER。
// 4. 名稱緩衝區（nMaxRdr／nMaxCard：ANSI 為位元組、Unicode 為字元）不足時寫回需要的大小並回 SCARD_E_NO_MEMORY。
// 5. 依外層的 lpfnConnect（或 dwShareMode 非 0 時內部 SCardConnect）連線，與檢查時的連線方式相同時沿用該連線（舊式結構即如此）；
//    dwShareMode 為 0 且沒有 lpfnConnect 時不連線（hCardHandle 為 NULL）。其餘檢查用的連線一律中斷。
// 限制：清單不會在對話框開啟期間偵測新插入的卡片；dwFlags 不回寫；以呼叫端回呼連線時 dwActiveProtocol 為 0。
// SCardDlgExtendedError 沒有公開文件說明其語義，不實作。
if(service.family=="scarddlg.dll"){
    constexpr std::uint32_t no_smartcard=0x8010000cU,cancelled_by_user=0x8010006eU,internal_error=0x80100001U,unknown_error=0x80100014U;
    const bool legacy=service.symbol.starts_with("GetOpenCardName"),wide=service.symbol.ends_with('W');
    const unsigned unit=x86_?4U:8U;
    // 結構欄位位移：DWORD 4 位元組、指標 unit 位元組，各自自然對齊；最後一項為以指標寬度對齊的結構大小。
    const auto layout=[unit](std::initializer_list<bool> pointers){
        std::vector<std::uint64_t> offsets;std::uint64_t at=0;
        for(const bool is_pointer:pointers){const std::uint64_t size=is_pointer?unit:4U;at=(at+size-1)/size*size;offsets.push_back(at);at+=size;}
        offsets.push_back((at+unit-1)/unit*unit);return offsets;};
    constexpr bool D=false,P=true;
    // OPENCARDNAME：dwStructSize、hwndOwner、hSCardContext、lpstrGroupNames、nMaxGroupNames、lpstrCardNames、nMaxCardNames、rgguidInterfaces、
    // cguidInterfaces、lpstrRdr、nMaxRdr、lpstrCard、nMaxCard、lpstrTitle、dwFlags、pvUserData、dwShareMode、dwPreferredProtocols、
    // dwActiveProtocol、lpfnConnect、lpfnCheck、lpfnDisconnect、hCardHandle。
    const auto old_layout=layout({D,P,P,P,D,P,D,P,D,P,D,P,D,P,D,P,D,D,D,P,P,P,P});
    // OPENCARDNAME_EX：dwStructSize、hSCardContext、hwndOwner、dwFlags、lpstrTitle、lpstrSearchDesc、hIcon、pOpenCardSearchCriteria、lpfnConnect、
    // pvUserData、dwShareMode、dwPreferredProtocols、lpstrRdr、nMaxRdr、lpstrCard、nMaxCard、dwActiveProtocol、hCardHandle。
    const auto ex_layout=layout({D,P,P,D,P,P,P,P,P,P,D,D,P,D,P,D,D,P});
    // OPENCARD_SEARCH_CRITERIA：dwStructSize、lpstrGroupNames、nMaxGroupNames、rgguidInterfaces、cguidInterfaces、lpstrCardNames、nMaxCardNames、
    // lpfnCheck、lpfnConnect、lpfnDisconnect、pvUserData、dwShareMode、dwPreferredProtocols。
    const auto criteria_layout=layout({D,P,D,P,D,P,D,P,P,P,P,D,D});
    if(!service_callback::completed(this,threads_.current,service.symbol,state)){
        // 先確認結構可讀且大小相符：失敗時尚未進入續行，也沒有任何連線。
        try{
            const auto info=arg(0);if(!info)return finish(invalid_parameter);
            const auto& offsets=legacy?old_layout:ex_layout;
            if(memory.load(GuestAddress{info},32)!=offsets.back())return finish(invalid_parameter);
            const auto owner=memory.load(GuestAddress{info+offsets[legacy?1:2]},static_cast<std::uint8_t>(unit*8));
            if(!dialog_owner(owner).has_value())return finish(1400U); // ERROR_INVALID_WINDOW_HANDLE
            if(!legacy){
                const auto criteria=memory.load(GuestAddress{info+ex_layout[7]},static_cast<std::uint8_t>(unit*8));
                if(criteria && memory.load(GuestAddress{criteria},32)!=criteria_layout.back())return finish(invalid_parameter);
            }
        }catch(const MemoryFault&){return finish(invalid_parameter);}
    }
    return nested_continuation(state,memory,service.symbol,[this,service,legacy,wide,old_layout,ex_layout,criteria_layout](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);
        const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
        const auto handle=[&](std::uint64_t value){return x86_?value&UINT32_MAX:value;};
        const auto pointer=[&](std::uint64_t at){return handle(m.load(GuestAddress{at},bits));};
        const auto dword=[&](std::uint64_t at){return static_cast<std::uint32_t>(m.load(GuestAddress{at},32));};
        const auto status_of=[](std::uint64_t value){return static_cast<std::uint32_t>(value&UINT32_MAX);};
        const auto api=[&](std::string_view name){return resolve("winscard.dll",name).value;};
        // 標題與搜尋說明：超過上限時截斷（Windows 不因過長而失敗，與 cryptui 相同）。
        const auto text=[&](std::uint64_t at,std::size_t limit)->std::u16string{
            if(!at)return {};
            if(wide)return read_utf16_truncated(m,GuestAddress{at},limit);
            std::string raw;
            try{raw=read_ansi(m,at,limit*2);}
            catch(const HostCallFault&){raw.resize(limit*2);m.read(GuestAddress{at},std::span(reinterpret_cast<std::uint8_t*>(raw.data()),raw.size()));}
            auto value=ansi_to_utf16_lossy(raw);if(value.size()>limit)value.resize(limit);return value;};
        // 多字串（以兩個 NUL 結尾）；limit 為呼叫端給的上限（ANSI 位元組、Unicode 字元），0 視為未指定。
        const auto multi=[&](std::uint64_t at,std::uint32_t limit){
            std::vector<std::u16string> out;if(!at)return out;
            const std::size_t cap=limit?std::min<std::size_t>(limit,65536):65536;
            for(std::size_t used=0;used<cap;){
                std::u16string item;
                if(wide){item=read_utf16(m,GuestAddress{at+used*2},cap-used);used+=item.size()+1;}
                else{const auto raw=read_ansi(m,at+used,cap-used);used+=raw.size()+1;item=ansi_to_utf16_lossy(raw);}
                if(item.empty())break;
                if(out.size()>=1024)throw CardError{invalid_parameter};
                out.push_back(std::move(item));
            }
            return out;};
        // 多字串內容（每項後接 NUL）；放進客體時再補一個 NUL 成為兩個 NUL 結尾，空清單為兩個 NUL。
        const auto join=[](const std::vector<std::u16string>& items){std::u16string out;for(const auto& item:items){out+=item;out.push_back(0);}if(items.empty())out.push_back(0);return out;};
        GuestScratch scratch(*this,m,s);
        // 依呼叫的字元集放進客體記憶體（回呼收到的字串）；ANSI 多字串同樣以兩個 NUL 結尾。
        const auto guest_text=[&](const std::u16string& value,bool use_wide)->std::uint64_t{
            if(use_wide){const auto at=scratch.text(value);require_card(at!=0,no_memory);return at;}
            const auto ansi=utf16_to_ansi(value);const auto at=scratch.allocate(ansi.size()+1);require_card(at!=0,no_memory);
            std::vector<std::uint8_t> bytes(ansi.begin(),ansi.end());bytes.push_back(0);m.write(GuestAddress{at},bytes);return at;};
        struct Request {
            std::uint64_t context{},owner{};std::uint32_t flags{};std::u16string title,prompt;
            std::uint64_t groups{},card_names{},interfaces{};std::uint32_t group_limit{},card_limit{},interface_count{};
            std::uint64_t check{},search_connect{},search_disconnect{},search_user{};std::uint32_t search_share{},search_protocols{};
            std::uint64_t connect{},user{};std::uint32_t share{},protocols{};
            std::uint64_t reader_out{},reader_size_at{},card_out{},card_size_at{},active_at{},handle_at{};
        } request;
        struct Candidate {
            std::u16string reader;std::vector<std::u16string> cards;
            std::uint64_t checked{};bool by_callback{};std::uint32_t share{},protocols{},active{};bool rejected{};
        };
        std::vector<Candidate> candidates;
        std::uint32_t result=success;std::exception_ptr escaped;
        std::uint64_t final_card=0;bool final_by_callback=false;bool delivered=false;
        try{
            const auto info=call(0);
            if(legacy){
                const auto& o=old_layout;
                require_card(info && dword(info)==o.back());
                request.owner=pointer(info+o[1]);request.context=pointer(info+o[2]);
                request.groups=pointer(info+o[3]);request.group_limit=dword(info+o[4]);
                request.card_names=pointer(info+o[5]);request.card_limit=dword(info+o[6]);
                request.interfaces=pointer(info+o[7]);request.interface_count=dword(info+o[8]);
                request.reader_out=pointer(info+o[9]);request.reader_size_at=info+o[10];
                request.card_out=pointer(info+o[11]);request.card_size_at=info+o[12];
                request.title=text(pointer(info+o[13]),1024);if(request.title.empty())request.title=u"選取智慧卡：";
                request.flags=dword(info+o[14]);request.user=pointer(info+o[15]);
                request.share=dword(info+o[16]);request.protocols=dword(info+o[17]);request.active_at=info+o[18];
                request.connect=pointer(info+o[19]);request.check=pointer(info+o[20]);request.search_disconnect=pointer(info+o[21]);request.handle_at=info+o[22];
                // 舊式結構的搜尋與結果共用同一組連線設定。
                request.search_connect=request.connect;request.search_user=request.user;request.search_share=request.share;request.search_protocols=request.protocols;
            }else{
                const auto& o=ex_layout;
                require_card(info && dword(info)==o.back());
                request.context=pointer(info+o[1]);request.owner=pointer(info+o[2]);request.flags=dword(info+o[3]);
                request.title=text(pointer(info+o[4]),1024);if(request.title.empty())request.title=u"選取智慧卡";
                request.prompt=text(pointer(info+o[5]),4096);
                const auto criteria=pointer(info+o[7]);
                request.connect=pointer(info+o[8]);request.user=pointer(info+o[9]);request.share=dword(info+o[10]);request.protocols=dword(info+o[11]);
                request.reader_out=pointer(info+o[12]);request.reader_size_at=info+o[13];
                request.card_out=pointer(info+o[14]);request.card_size_at=info+o[15];
                request.active_at=info+o[16];request.handle_at=info+o[17];
                if(criteria){
                    const auto& c=criteria_layout;
                    require_card(dword(criteria)==c.back());
                    request.groups=pointer(criteria+c[1]);request.group_limit=dword(criteria+c[2]);
                    request.interfaces=pointer(criteria+c[3]);request.interface_count=dword(criteria+c[4]);
                    request.card_names=pointer(criteria+c[5]);request.card_limit=dword(criteria+c[6]);
                    request.check=pointer(criteria+c[7]);request.search_connect=pointer(criteria+c[8]);request.search_disconnect=pointer(criteria+c[9]);
                    request.search_user=pointer(criteria+c[10]);request.search_share=dword(criteria+c[11]);request.search_protocols=dword(criteria+c[12]);
                }
            }
            if(request.prompt.empty())request.prompt=u"請選取要使用的智慧卡。";
            // SC_DLG_MINIMAL_UI（1）、SC_DLG_NO_UI（2）、SC_DLG_FORCE_UI（4）互斥。
            require_card(!(request.flags&~7U) && std::popcount(request.flags)<=1);
            require_card(request.interface_count<=1024 && (!request.interface_count || request.interfaces));
            if(request.interface_count)m.check(GuestAddress{request.interfaces},std::uint64_t{request.interface_count}*16,Access::Read);
            auto groups=multi(request.groups,request.group_limit);if(groups.empty())groups.push_back(u"SCard$DefaultReaders");
            std::vector<std::u16string> wanted;for(auto& name:multi(request.card_names,request.card_limit))wanted.push_back(registry_text_fold(std::move(name))); // 與卡片資料庫鍵相同的不分大小寫比對
            const auto size_slot=scratch.allocate(16);require_card(size_slot!=0,no_memory);
            // 讀卡機：先取大小再取內容；沒有讀卡機時 SCARD_E_NO_READERS_AVAILABLE。
            const auto groups_text=scratch.text(join(groups));require_card(groups_text!=0,no_memory);
            m.store(GuestAddress{size_slot},32,0);
            auto status=status_of(co_await service_callback::call_value(api("SCardListReadersW"),{request.context,groups_text,0,size_slot}));
            if(status)throw CardError{status};
            auto chars=dword(size_slot);require_card(chars>=2 && chars<=65536,unexpected);
            const auto reader_text=scratch.allocate(std::size_t{chars}*2);require_card(reader_text!=0,no_memory);
            m.store(GuestAddress{size_slot},32,chars);
            status=status_of(co_await service_callback::call_value(api("SCardListReadersW"),{request.context,groups_text,reader_text,size_slot}));
            if(status)throw CardError{status};
            std::vector<std::u16string> readers;
            for(std::uint64_t at=reader_text,end=reader_text+std::uint64_t{chars}*2;at<end && readers.size()<256;){
                auto item=read_utf16(m,GuestAddress{at},static_cast<std::size_t>((end-at)/2));if(item.empty())break;at+=(item.size()+1)*2;readers.push_back(std::move(item));
            }
            if(readers.empty())throw CardError{readers_unavailable};
            // SCARD_READERSTATEW：szReader、pvUserData、dwCurrentState、dwEventState、cbAtr、rgbAtr[36]；目前狀態 UNAWARE、逾時 0 立即取得。
            const std::uint64_t entry=(2*unit+12+36+unit-1)/unit*unit;
            const auto states=scratch.allocate(static_cast<std::size_t>(entry*readers.size()));require_card(states!=0,no_memory);
            for(std::size_t i=0;i<readers.size();++i){
                const auto at=states+i*entry;std::vector<std::uint8_t> zero(static_cast<std::size_t>(entry));m.write(GuestAddress{at},zero);
                const auto name=scratch.text(readers[i]);require_card(name!=0,no_memory);m.store(GuestAddress{at},bits,name);
            }
            status=status_of(co_await service_callback::call_value(api("SCardGetStatusChangeW"),{request.context,0,states,readers.size()}));
            if(status && status!=timeout)throw CardError{status};
            for(std::size_t i=0;i<readers.size();++i){
                const auto at=states+i*entry;const auto events=dword(at+2*unit+4);
                // SCARD_STATE_PRESENT（0x20）；SCARD_STATE_UNAVAILABLE（8）、SCARD_STATE_MUTE（0x200）的卡片無法使用。
                if(!(events&0x20U) || (events&0x208U))continue;
                const auto atr_length=std::min<std::uint32_t>(dword(at+2*unit+8),36);if(!atr_length)continue;
                m.store(GuestAddress{size_slot},32,0);
                std::vector<std::u16string> names;
                if(!status_of(co_await service_callback::call_value(api("SCardListCardsW"),{request.context,at+2*unit+12,request.interfaces,request.interface_count,0,size_slot}))){
                    const auto count=dword(size_slot);
                    if(count>=2 && count<=65536){
                        const auto list=scratch.allocate(std::size_t{count}*2);require_card(list!=0,no_memory);m.store(GuestAddress{size_slot},32,count);
                        if(!status_of(co_await service_callback::call_value(api("SCardListCardsW"),{request.context,at+2*unit+12,request.interfaces,request.interface_count,list,size_slot})))
                            for(std::uint64_t p=list,end=list+std::uint64_t{count}*2;p<end && names.size()<256;){
                                auto item=read_utf16(m,GuestAddress{p},static_cast<std::size_t>((end-p)/2));if(item.empty())break;p+=(item.size()+1)*2;names.push_back(std::move(item));
                            }
                    }
                }
                if(!wanted.empty()){
                    std::erase_if(names,[&](const std::u16string& name){return std::find(wanted.begin(),wanted.end(),registry_text_fold(name))==wanted.end();});
                    if(names.empty())continue;
                }else if(request.interface_count && names.empty())continue;
                Candidate item;item.reader=readers[i];item.cards=std::move(names);candidates.push_back(std::move(item));
            }
            // 檢查：逐張連線並交給 lpfnCheck，回 FALSE 的卡片中斷並排除。
            if(request.check){
                for(auto& item:candidates){
                    std::uint64_t card=0;
                    if(request.search_connect){
                        const auto reader=guest_text(item.reader,wide),cards=guest_text(join(item.cards),wide);
                        card=handle(co_await service_callback::call_value(request.search_connect,{request.context,reader,cards,request.search_user}));item.by_callback=true;
                    }else{
                        item.share=request.search_share?request.search_share:2U;item.protocols=request.search_protocols?request.search_protocols:3U; // SCARD_SHARE_SHARED、T0|T1
                        const auto reader=guest_text(item.reader,true);m.store(GuestAddress{size_slot},bits,0);m.store(GuestAddress{size_slot+8},32,0);
                        if(!status_of(co_await service_callback::call_value(api("SCardConnectW"),{request.context,reader,item.share,item.protocols,size_slot,size_slot+8}))){
                            card=pointer(size_slot);item.active=dword(size_slot+8);
                        }
                    }
                    if(!card){item.rejected=true;continue;}
                    item.checked=card;
                    if(!status_of(co_await service_callback::call_value(request.check,{request.context,card,request.search_user}))){
                        item.checked=0;item.rejected=true;
                        if(item.by_callback && request.search_disconnect)(void)co_await service_callback::call_value(request.search_disconnect,{request.context,card,request.search_user});
                        else (void)co_await service_callback::call_value(api("SCardDisconnect"),{card,0}); // SCARD_LEAVE_CARD
                    }
                }
                std::erase_if(candidates,[](const Candidate& item){return item.rejected;});
            }
            // 選取。
            std::size_t chosen=0;
            if(request.flags&2U){if(candidates.empty())throw CardError{no_smartcard};}
            else if(!(request.flags&1U) || candidates.size()!=1){
                if(!native_gui_)throw CardError{candidates.empty()?no_smartcard:50U}; // 沒有圖形介面：ERROR_NOT_SUPPORTED
                std::u16string labels;
                for(const auto& item:candidates){labels+=item.reader+u" — "+(item.cards.empty()?std::u16string(u"（資料庫中沒有這張卡片的名稱）"):item.cards.front());labels.push_back(0);}
                if(labels.empty())labels.push_back(0);
                auto prompt=request.prompt;if(candidates.empty())prompt+=u"（沒有找到符合條件的智慧卡，請插入卡片後重試。）";
                const auto title_text=scratch.text(request.title),prompt_text=scratch.text(prompt),label_text=scratch.text(labels);
                require_card(title_text && prompt_text && label_text,no_memory);
                const auto index=handle(co_await service_callback::call_value(resolve("internal-selection","SelectionDialog").value,
                    {request.owner,title_text,prompt_text,label_text,candidates.size()}));
                if(index==0)throw CardError{cancelled_by_user};
                if(index>candidates.size())throw CardError{internal_error};
                chosen=static_cast<std::size_t>(index-1);
            }
            auto& pick=candidates[chosen];
            // 名稱緩衝區：不足時寫回需要的大小（含結尾 NUL）。
            const std::u16string card_name=pick.cards.empty()?std::u16string{}:pick.cards.front();
            const auto units=[&](const std::u16string& value)->std::uint32_t{return static_cast<std::uint32_t>((wide?value.size():utf16_to_ansi(value).size())+1);};
            const auto reader_units=units(pick.reader),card_units=units(card_name);bool small=false;
            if(!request.reader_out || dword(request.reader_size_at)<reader_units){m.store(GuestAddress{request.reader_size_at},32,reader_units);small=true;}
            if(!request.card_out || dword(request.card_size_at)<card_units){m.store(GuestAddress{request.card_size_at},32,card_units);small=true;}
            if(small)throw CardError{no_memory};
            // 結果連線：與檢查時相同的方式沿用該連線，否則依外層設定重新連線。
            std::uint32_t active=0;
            const bool callback_mode=request.connect!=0,internal_mode=!callback_mode && request.share;
            if(pick.checked && ((callback_mode && pick.by_callback && request.connect==request.search_connect && request.user==request.search_user) ||
                                (internal_mode && !pick.by_callback && request.share==pick.share && request.protocols==pick.protocols))){
                final_card=pick.checked;final_by_callback=pick.by_callback;active=pick.active;pick.checked=0;
            }else{
                // 不沿用時先中斷所選卡片的檢查連線，再依外層設定連線（獨占模式下兩條連線不能並存）。
                if(pick.checked){
                    if(pick.by_callback && request.search_disconnect)(void)co_await service_callback::call_value(request.search_disconnect,{request.context,pick.checked,request.search_user});
                    else (void)co_await service_callback::call_value(api("SCardDisconnect"),{pick.checked,0}); // SCARD_LEAVE_CARD
                    pick.checked=0;
                }
                if(callback_mode){
                    const auto reader=guest_text(pick.reader,wide),cards=guest_text(join(pick.cards),wide);
                    final_card=handle(co_await service_callback::call_value(request.connect,{request.context,reader,cards,request.user}));final_by_callback=true;
                    if(!final_card)throw CardError{unknown_error};
                }else if(internal_mode){
                    const auto reader=guest_text(pick.reader,true);m.store(GuestAddress{size_slot},bits,0);m.store(GuestAddress{size_slot+8},32,0);
                    status=status_of(co_await service_callback::call_value(api("SCardConnectW"),{request.context,reader,request.share,request.protocols,size_slot,size_slot+8}));
                    if(status)throw CardError{status};
                    final_card=pointer(size_slot);active=dword(size_slot+8);
                }
            }
            const auto write_name=[&](std::uint64_t at,const std::u16string& value){
                std::vector<std::uint8_t> bytes;
                if(wide)bytes=utf16_bytes(value);else{const auto ansi=utf16_to_ansi(value);bytes.assign(ansi.begin(),ansi.end());bytes.push_back(0);}
                m.write(GuestAddress{at},bytes);};
            write_name(request.reader_out,pick.reader);write_name(request.card_out,card_name);
            m.store(GuestAddress{request.active_at},32,active);m.store(GuestAddress{request.handle_at},bits,final_card);
            delivered=true;
        }
        catch(const CardError& error){result=error.code;}
        catch(const MemoryFault&){result=invalid_parameter;}
        catch(const HostCallFault&){result=invalid_parameter;}
        catch(const std::invalid_argument&){result=invalid_parameter;} // 多字串項目超過 nMax*，或 ANSI 轉換失敗（A 版同樣是 SCARD_E_INVALID_PARAMETER）
        catch(const std::bad_alloc&){result=no_memory;}
        catch(...){escaped=std::current_exception();}
        // 中斷其餘檢查用的連線；失敗時連同已建立的結果連線。
        for(const auto& item:candidates){
            if(!item.checked)continue;
            if(item.by_callback && request.search_disconnect)(void)co_await service_callback::call_value(request.search_disconnect,{request.context,item.checked,request.search_user});
            else (void)co_await service_callback::call_value(api("SCardDisconnect"),{item.checked,0});
        }
        if(!delivered && final_card){
            if(final_by_callback && request.search_disconnect && request.connect==request.search_connect)
                (void)co_await service_callback::call_value(request.search_disconnect,{request.context,final_card,request.search_user});
            else (void)co_await service_callback::call_value(api("SCardDisconnect"),{final_card,0});
        }
        if(escaped)std::rethrow_exception(escaped);
        call.return_to(s,result);co_return std::nullopt;
    });
}
