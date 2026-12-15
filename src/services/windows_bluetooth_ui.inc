// bthprops／irprops 的藍牙使用者介面（windows_bluetooth.cpp 的 invoke_bluetooth 引入）：BluetoothSelectDevices／BluetoothSelectDevicesFree、
// BluetoothDisplayDeviceProperties、BluetoothAuthenticateDevice、BluetoothAuthenticateMultipleDevices，以及 bluetoothapis 的 BluetoothAuthenticateDeviceEx。
// - 裝置清單以客體可見的 BluetoothFindFirstDevice／FindNextDevice 列舉（與一般列舉同一份宿主資料），選取用共用的 internal-selection 清單對話框；
//   fShowAuthenticated／fShowRemembered／fShowUnknown 決定列出的裝置（三者皆 FALSE 時全部列出；fShowUnknown 會發出短暫的 inquiry 探索新裝置），
//   prgClassOfDevices 依 major／minor 類別篩選（major 為 0 的項目不限制），pfnDeviceCallback 回 FALSE 的裝置不列出。對話框一次選取一個裝置，
//   pDevices 為本函式配置的 BLUETOOTH_DEVICE_INFO 陣列（cNumDevices＝1），以 BluetoothSelectDevicesFree 釋放。
// - 配對由宿主系統處理（沙箱不代理 PIN／SSP 交換）：驗證 API 請使用者在系統的藍牙設定中完成配對，按「確定」後重新讀取裝置狀態並更新
//   BLUETOOTH_DEVICE_INFO；仍未配對時可重試或取消（ERROR_CANCELLED）。裝置已標記為已驗證時回 ERROR_NO_MORE_ITEMS。透明模式（指定 PIN）與
//   OOB 資料無法交給宿主，回 ERROR_NOT_SUPPORTED。BluetoothSelectDevices 的 fForceAuthentication 使用同一流程，結果由 fAuthenticated 判斷。
// - BluetoothDisplayDeviceProperties 以唯讀訊息方塊顯示裝置的名稱、位址、類別、連線／配對狀態與時間（先向宿主重新讀取）。
// 限制：不提供「新增裝置」精靈（fAddNewDeviceWizard、fSkipServicesPage 不改變結果）；選取對話框不支援多選。
if(name=="BluetoothSelectDevices" || name=="BluetoothSelectDevicesFree" || name=="BluetoothDisplayDeviceProperties" ||
   name=="BluetoothAuthenticateDevice" || name=="BluetoothAuthenticateMultipleDevices" || name=="BluetoothAuthenticateDeviceEx"){
    const bool select=name=="BluetoothSelectDevices",properties=name=="BluetoothDisplayDeviceProperties",multiple=name=="BluetoothAuthenticateMultipleDevices";
    const bool boolean=select || properties || name=="BluetoothSelectDevicesFree";
    const unsigned params_size=x86_?60U:88U;constexpr unsigned info_size=560;
    // BOOL API 以 SetLastError 回報，驗證 API 直接回傳 Win32 錯誤碼。
    const auto reply=[&](std::uint32_t error){if(boolean && error)last_error_=error;call.return_to(state,boolean?(error?0U:1U):error);return std::optional<std::uint32_t>{};};
    const unsigned devices_at=x86_?56U:80U,count_at=x86_?52U:72U;
    try{
        if(name=="BluetoothSelectDevicesFree"){
            // 只有 BluetoothSelectDevices 成功配置的 pDevices 可釋放；沒有可釋放的資源時回 FALSE。
            if(!call(0))return reply(87);
            memory.check(GuestAddress{call(0)},params_size,Access::Write);if(memory.load(GuestAddress{call(0)},32)!=params_size)return reply(1306);
            const auto devices=memory.load(GuestAddress{call(0)+devices_at},x86_?32:64);
            if(!devices || !bluetooth_selections_.erase(devices)){call.return_to(state,0);return std::nullopt;}
            (void)free_heap(memory,devices,state);
            memory.store(GuestAddress{call(0)+devices_at},x86_?32:64,0);memory.store(GuestAddress{call(0)+count_at},32,0);
            return reply(0);
        }
        if(!service_callback::completed(this,threads_.current,service.symbol,state)){
            const auto owner=select?0:call(0);
            if(!dialog_owner(owner).has_value())return reply(1400);
            if(select){
                if(!call(0))return reply(87);
                const auto p=call(0);memory.check(GuestAddress{p},params_size,Access::Write);
                if(memory.load(GuestAddress{p},32)!=params_size)return reply(1306); // ERROR_REVISION_MISMATCH
                const auto classes=static_cast<std::uint32_t>(memory.load(GuestAddress{p+4},32));const auto pairs=memory.load(GuestAddress{p+8},x86_?32:64);
                if(classes>1024 || (classes && !pairs))return reply(87);
                const auto parent=memory.load(GuestAddress{p+(x86_?16U:24U)},x86_?32:64);if(!dialog_owner(parent).has_value())return reply(1400);
                if(classes)memory.check(GuestAddress{pairs},std::size_t{classes}*(x86_?8U:16U),Access::Read);
            }else{
                // BLUETOOTH_DEVICE_INFO：dwSize 必須是 560，位址不可為 0。
                const auto first=multiple?call(3):call(properties?1:2);const auto count=multiple?static_cast<std::uint32_t>(call(2)):1U;
                if(!first || !count || count>64)return reply(87);
                memory.check(GuestAddress{first},std::size_t{count}*info_size,Access::Write);
                bool pending=false;
                for(std::uint32_t i=0;i<count;++i){
                    const auto at=first+std::uint64_t{i}*info_size;
                    if(memory.load(GuestAddress{at},32)!=info_size || !(memory.load(GuestAddress{at+8},64)&0xffffffffffffULL))return reply(87);
                    if(!memory.load(GuestAddress{at+28},32))pending=true;
                }
                if(name=="BluetoothAuthenticateDevice" && call(3)){
                    // 透明模式：PIN 長度不可超過 BLUETOOTH_MAX_PASSKEY_SIZE（16）；PIN 無法交給宿主的配對流程。
                    if(static_cast<std::uint32_t>(call(4))>16)return reply(87);
                    return reply(pending?50U:259U);
                }
                if(name=="BluetoothAuthenticateDeviceEx"){
                    const auto requirement=static_cast<std::uint32_t>(call(4));if(requirement>5 && requirement!=0xff)return reply(87);
                    if(call(3))return reply(pending?50U:259U); // OOB 資料無法交給宿主
                }
                if(!properties && !pending)return reply(259); // ERROR_NO_MORE_ITEMS：裝置都已標記為已驗證
            }
            if(!native_gui_)return reply(50); // 沒有互動桌面時無法顯示對話框
        }
    }catch(const MemoryFault&){return reply(998);}
    std::vector<std::uint32_t> masks;std::u16string info_text;
    if(select && !service_callback::completed(this,threads_.current,service.symbol,state)){
        try{
            const auto p=call(0);const auto classes=static_cast<std::uint32_t>(memory.load(GuestAddress{p+4},32));const auto pairs=memory.load(GuestAddress{p+8},x86_?32:64);
            for(std::uint32_t i=0;i<classes;++i)masks.push_back(static_cast<std::uint32_t>(memory.load(GuestAddress{pairs+std::uint64_t{i}*(x86_?8U:16U)},32)));
            if(const auto text=memory.load(GuestAddress{p+(x86_?12U:16U)},x86_?32:64))info_text=read_utf16_truncated(memory,GuestAddress{text},4096);
        }catch(const MemoryFault&){return reply(998);}
        catch(const std::invalid_argument&){return reply(87);}
    }
    return nested_continuation(state,memory,service.symbol,[this,service,select,properties,multiple,boolean,params_size,devices_at,count_at,masks=std::move(masks),info_text=std::move(info_text)](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);
        const auto done=[&](std::uint32_t error){if(boolean && error)last_error_=error;call.return_to(s,boolean?(error?0U:1U):error);return std::optional<std::uint32_t>{};};
        const auto value=[&](std::uint64_t raw){return x86_?raw&UINT32_MAX:raw;};
        const auto word=[](const std::vector<std::uint8_t>& bytes,std::size_t at){return std::uint32_t{bytes[at]}|(std::uint32_t{bytes[at+1]}<<8)|(std::uint32_t{bytes[at+2]}<<16)|(std::uint32_t{bytes[at+3]}<<24);};
        // 裝置名稱（szName，NUL 結尾）與「XX:XX:XX:XX:XX:XX」位址（rgBytes[0] 為最低位元組）。
        const auto device_name=[](const std::vector<std::uint8_t>& bytes){
            std::u16string text;for(std::size_t at=64;at+1<bytes.size() && text.size()<248;at+=2){const auto c=static_cast<char16_t>(bytes[at]|(bytes[at+1]<<8));if(!c)break;text.push_back(c);}
            return text.empty()?std::u16string(u"（未命名的裝置）"):text;};
        const auto device_address=[](const std::vector<std::uint8_t>& bytes){
            static constexpr char digits[]="0123456789ABCDEF";std::u16string text;
            for(int i=5;i>=0;--i){const auto b=bytes[8+static_cast<std::size_t>(i)];text.push_back(static_cast<char16_t>(digits[b>>4]));text.push_back(static_cast<char16_t>(digits[b&15]));if(i)text.push_back(u':');}
            return text;};
        std::uint32_t error=0;
        try{
            GuestScratch scratch(*this,m,s);
            const auto info=scratch.allocate(560);if(!info)co_return done(8);
            const auto owner=dialog_owner(select?m.load(GuestAddress{call(0)+(x86_?16U:24U)},x86_?32:64):call(0)).value_or(0);
            const auto radio=select || properties?0:call(1);
            const auto read_info=[&](std::uint64_t at){std::vector<std::uint8_t> bytes(560);m.read(GuestAddress{at},bytes);return bytes;};
            // 以 BluetoothGetDeviceInfo 重新讀取一個裝置；成功時寫回 target（保留 dwSize）。
            const auto refresh=[&](std::uint64_t target)->service_callback::Task<bool>{
                auto bytes=read_info(target);m.write(GuestAddress{info},bytes);m.store(GuestAddress{info},32,560);
                const auto status=static_cast<std::uint32_t>(co_await service_callback::call_value(resolve("bthprops.cpl","BluetoothGetDeviceInfo").value,{radio,info}));
                if(status)co_return false;
                bytes=read_info(info);m.write(GuestAddress{target},bytes);co_return true;
            };
            // 宿主配對流程：請使用者在系統設定中配對，再重新讀取尚未驗證的裝置；全部完成回 0，取消回 ERROR_CANCELLED。
            const auto pair=[&](std::vector<std::uint64_t> targets)->service_callback::Task<std::uint32_t>{
                for(bool retry=false;;retry=true){
                    std::u16string names;std::size_t remaining=0;
                    for(const auto target:targets){
                        if(m.load(GuestAddress{target+28},32))continue;const auto bytes=read_info(target);
                        if(remaining<16)names+=u"\n・"+device_name(bytes)+u"（"+device_address(bytes)+u"）";++remaining;
                    }
                    if(!remaining)co_return 0;
                    if(remaining>16)names+=u"\n・…";
                    const auto text=scratch.text((retry?u"下列藍牙裝置尚未完成配對：":u"請在 macOS「系統設定」的「藍牙」中與下列裝置配對（或確認已配對）：")+names+
                        (retry?u"\n\n完成配對後按「重試」，或按「取消」放棄。":u"\n\n完成後按「確定」，或按「取消」放棄。"));
                    const auto caption=scratch.text(u"藍牙裝置驗證");if(!text || !caption)throw std::bad_alloc();
                    const auto answer=static_cast<std::uint32_t>(co_await service_callback::call_value(resolve("user32.dll","MessageBoxW").value,{owner,text,caption,retry?0x35U:0x41U})); // MB_RETRYCANCEL／MB_OKCANCEL
                    if(answer!=1 && answer!=4)co_return 1223; // IDOK／IDRETRY 以外：ERROR_CANCELLED
                    for(const auto target:targets)if(!m.load(GuestAddress{target+28},32))(void)co_await refresh(target);
                }
            };
            if(properties){
                // 宿主沒有這個裝置時顯示呼叫端提供的資料。
                const auto target=call(1);(void)co_await refresh(target);
                const auto bytes=read_info(target);const auto cod=word(bytes,16);const auto major=(cod>>8)&0x1fU;
                static constexpr std::array<const char16_t*,10> majors{u"其他",u"電腦",u"電話",u"網路存取點",u"音訊／視訊",u"周邊裝置",u"影像裝置",u"穿戴式裝置",u"玩具",u"健康裝置"};
                const auto when=[&](std::size_t at)->std::u16string{
                    const auto field=[&](unsigned index){return static_cast<unsigned>(bytes[at+index*2]|(bytes[at+index*2+1]<<8));};
                    if(!field(0))return u"未知";char buffer[32];std::snprintf(buffer,sizeof buffer,"%04u-%02u-%02u %02u:%02u:%02u",field(0),field(1),field(3),field(4),field(5),field(6));
                    return utf8_to_utf16(buffer);};
                char hex[16];std::snprintf(hex,sizeof hex,"0x%06X",cod&0xffffffU);
                const auto text=scratch.text(u"名稱："+device_name(bytes)+u"\n位址："+device_address(bytes)+u"\n類別："+
                    (major<majors.size()?std::u16string(majors[major]):major==0x1f?std::u16string(u"未分類"):std::u16string(u"保留"))+u"（"+utf8_to_utf16(hex)+u"）\n狀態："+
                    (word(bytes,20)?u"已連線":u"未連線")+u"、"+(word(bytes,28)?u"已配對":u"未配對")+u"、"+(word(bytes,24)?u"已記住":u"未記住")+
                    u"\n上次看到："+when(32)+u"\n上次使用："+when(48));
                const auto caption=scratch.text(device_name(bytes)+u" 內容");if(!text || !caption)co_return done(8);
                (void)co_await service_callback::call_value(resolve("user32.dll","MessageBoxW").value,{owner,text,caption,0x40U}); // MB_OK｜MB_ICONINFORMATION
                co_return done(0);
            }
            if(!select){
                std::vector<std::uint64_t> targets;const auto count=multiple?static_cast<std::uint32_t>(call(2)):1U;const auto first=multiple?call(3):call(2);
                for(std::uint32_t i=0;i<count;++i)targets.push_back(first+std::uint64_t{i}*560);
                error=co_await pair(std::move(targets));
                co_return done(error);
            }
            // BluetoothSelectDevices：列舉、篩選、選取。
            const auto p=call(0);const auto field=[&](unsigned x86_offset,unsigned x64_offset){return static_cast<std::uint32_t>(m.load(GuestAddress{p+(x86_?x86_offset:x64_offset)},32));};
            bool authenticated=field(24,36)!=0,remembered=field(28,40)!=0,unknown=field(32,44)!=0;const bool force=field(20,32)!=0;
            if(!authenticated && !remembered && !unknown)authenticated=remembered=unknown=true;
            const auto callback=m.load(GuestAddress{p+(x86_?44U:56U)},x86_?32:64),parameter=m.load(GuestAddress{p+(x86_?48U:64U)},x86_?32:64);
            // BLUETOOTH_DEVICE_SEARCH_PARAMS：dwSize、fReturnAuthenticated、fReturnRemembered、fReturnUnknown、fReturnConnected、fIssueInquiry、
            // cTimeoutMultiplier（2＝約 2.56 秒）、hRadio（NULL＝全部）。
            const unsigned search_size=x86_?32U:40U;const auto search=scratch.allocate(search_size);if(!search)co_return done(8);
            m.write(GuestAddress{search},std::vector<std::uint8_t>(search_size));
            m.store(GuestAddress{search},32,search_size);m.store(GuestAddress{search+4},32,authenticated);m.store(GuestAddress{search+8},32,remembered);
            m.store(GuestAddress{search+12},32,unknown);m.store(GuestAddress{search+20},32,unknown);m.store(GuestAddress{search+24},8,2);
            std::vector<std::vector<std::uint8_t>> devices;std::u16string labels;
            m.store(GuestAddress{info},32,560);
            const auto found=value(co_await service_callback::call_value(resolve("bthprops.cpl","BluetoothFindFirstDevice").value,{search,info}));
            if(!found){
                const auto status=static_cast<std::uint32_t>(co_await service_callback::call_value(resolve("kernel32.dll","GetLastError").value,{}));
                if(status!=259)co_return done(status?status:31U); // ERROR_NO_MORE_ITEMS 以外的錯誤（例如沒有藍牙無線電）直接回報
            }else{
                for(unsigned guard=0;guard<256;++guard){
                    const auto bytes=read_info(info);const auto cod=word(bytes,16);
                    // BLUETOOTH_COD_PAIRS：指定的 major（及 minor）必須相符；major 為 0 的項目不限制。
                    bool listed=masks.empty();
                    for(const auto mask:masks){
                        const auto major=(mask>>8)&0x1fU,minor=(mask>>2)&0x3fU;
                        if(!major || (major==((cod>>8)&0x1fU) && (!minor || minor==((cod>>2)&0x3fU)))){listed=true;break;}
                    }
                    if(listed && callback)listed=(co_await service_callback::call_value(callback,{parameter,info})&UINT32_MAX)!=0;
                    if(listed){
                        auto label=device_name(bytes)+u"（"+device_address(bytes)+u"）";
                        if(word(bytes,20))label+=u"・已連線";if(word(bytes,28))label+=u"・已配對";else if(word(bytes,24))label+=u"・已記住";
                        labels+=label;labels.push_back(0);devices.push_back(bytes);
                    }
                    m.store(GuestAddress{info},32,560);
                    if(!(co_await service_callback::call_value(resolve("bthprops.cpl","BluetoothFindNextDevice").value,{found,info})&UINT32_MAX))break;
                }
                (void)co_await service_callback::call_value(resolve("bthprops.cpl","BluetoothFindDeviceClose").value,{found});
            }
            if(labels.empty())labels.push_back(0);
            auto prompt=info_text.empty()?std::u16string(u"選取要使用的藍牙裝置。"):info_text;if(devices.empty())prompt+=u"\n（沒有找到符合條件的藍牙裝置。）";
            const auto title_text=scratch.text(u"選取藍牙裝置"),prompt_text=scratch.text(prompt),label_text=scratch.text(labels);
            if(!title_text || !prompt_text || !label_text)co_return done(8);
            const auto index=value(co_await service_callback::call_value(resolve("internal-selection","SelectionDialog").value,{owner,title_text,prompt_text,label_text,devices.size()}));
            if(index==0 || index>devices.size())co_return done(1223); // ERROR_CANCELLED
            const auto output=allocate_heap(m,560);if(!output)co_return done(8);
            try{
                m.write(GuestAddress{output},devices[static_cast<std::size_t>(index-1)]);m.store(GuestAddress{output},32,560);
                if(force && !m.load(GuestAddress{output+28},32))error=co_await pair({output}); // fForceAuthentication：結果由 fAuthenticated 判斷
                m.check(GuestAddress{p},params_size,Access::Write);
            }catch(...){(void)free_heap(m,output,s);throw;}
            if(error==1223){(void)free_heap(m,output,s);co_return done(1223);}
            bluetooth_selections_.insert(output);
            m.store(GuestAddress{p+devices_at},x86_?32:64,output);m.store(GuestAddress{p+count_at},32,1);
            co_return done(0);
        }catch(const MemoryFault&){error=998;}
        catch(const std::bad_alloc&){error=8;}
        catch(const std::invalid_argument&){error=87;}
        co_return done(error);
    });
}
