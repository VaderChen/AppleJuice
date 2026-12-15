// rasapi32.dll 的遠端存取用戶端（ras.h／raserror.h）。包含於 invoke_compatibility 開頭。
// 沙盒的實際狀態：遠端存取服務可用，但沒有任何撥號／VPN 裝置、電話簿是空的、沒有連線。
// 因此列舉回傳 0 筆；指名電話簿項目的操作回 ERROR_CANNOT_FIND_PHONEBOOK_ENTRY；連線 handle 一律無效；
// 建立項目與撥號因為沒有可繫結的裝置而失敗。自動撥號的開關與參數保存在本程序。
// 限制：RasGetErrorString 只內建常用訊息，其餘錯誤碼給通用訊息；未指名項目的預設屬性查詢（RasGetEntryProperties 的空名稱）未提供。
// RasGetCountryInfo 使用 dialing_codes.hpp 的電話國家清單（國碼依 ITU-T E.164，英文名稱；國家識別碼編排見該檔說明）。
if(service.family=="rasapi32.dll"){
    struct RasState{std::map<std::uint32_t,std::uint32_t> autodial_parameters;std::map<std::uint32_t,bool> autodial_enabled;};
    static std::mutex ras_guard;static std::map<const WindowsServices*,RasState> ras_states;
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;
    const bool wide=symbol.ends_with('W');const bool suffixed=wide || symbol.ends_with('A');
    const auto base=suffixed?symbol.substr(0,symbol.size()-1):symbol;
    const auto finish=[&](std::uint32_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    const auto d=[&](unsigned index){return static_cast<std::uint32_t>(arg(index));};
    const auto text=[&](std::uint64_t pointer){return !pointer?std::u16string{}:wide?read_utf16(memory,GuestAddress{pointer},1024):ansi_to_utf16_lossy(read_ansi(memory,pointer,1024));};
    const auto zero=[&](std::uint64_t pointer){if(pointer){memory.check(GuestAddress{pointer},4,Access::Write);memory.store(GuestAddress{pointer},32,0);}};
    constexpr std::uint32_t invalid_parameter=87,invalid_handle=6,invalid_name=123,invalid_size=632,port_not_available=633,device_missing=608,no_entry=623,buffer_small=603;
    // 項目名稱：1～256 個字元，不可含 | > < ? * \ / : 且不可只有空白或以句點開頭。
    const auto valid_name=[](const std::u16string& name){
        if(name.empty() || name.size()>256 || name.front()==u'.' || name.find_first_not_of(u' ')==name.npos)return false;
        return name.find_first_of(u"|><?*\\/:")==name.npos;};
    try{
        if(base=="RasEnumConnections" || base=="RasEnumDevices" || base=="RasEnumEntries"){
            // (緩衝區, lpcb, lpcCount)；RasEnumEntries 前面多 (reserved, lpszPhonebook)。緩衝區第一個欄位 dwSize 必須已填。
            const unsigned first=base=="RasEnumEntries"?2U:0U;
            if(first && arg(0))return finish(invalid_parameter);
            if(!arg(first+1) || !arg(first+2))return finish(invalid_parameter);
            const auto capacity=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(first+1)},32));
            if(arg(first) && capacity>=4 && !memory.load(GuestAddress{arg(first)},32))return finish(invalid_size);
            zero(arg(first+1));zero(arg(first+2));return finish(0);
        }
        if(base=="RasEnumAutodialAddresses"){
            // (lppAddresses, lpdwcbAddresses, lpdwcAddresses)
            if(!arg(1) || !arg(2))return finish(invalid_parameter);zero(arg(1));zero(arg(2));return finish(0);
        }
        if(base=="RasGetAutodialAddress"){
            // (lpszAddress, lpdwReserved, lpAutoDialEntries, lpdwcbAutoDialEntries, lpdwcAutoDialEntries)：沒有任何自動撥號位址。
            if(arg(1) || !arg(3) || !arg(4))return finish(invalid_parameter);zero(arg(3));zero(arg(4));return finish(2);
        }
        if(base=="RasSetAutodialAddress"){
            // (lpszAddress, dwReserved, lpAutoDialEntries, dwcbAutoDialEntries, dwcAutoDialEntries)：移除（項目為 NULL）成功；新增需要電話簿項目。
            if(d(1))return finish(invalid_parameter);return finish(arg(2) && d(4)?no_entry:0U);
        }
        if(base=="RasGetAutodialEnable" || base=="RasSetAutodialEnable"){
            // (dwDialingLocation, lpfEnabled｜fEnabled)
            const std::lock_guard lock(ras_guard);auto& enabled=ras_states[this].autodial_enabled;
            if(base=="RasSetAutodialEnable"){enabled[d(0)]=d(1)!=0;return finish(0);}
            if(!arg(1))return finish(invalid_parameter);memory.check(GuestAddress{arg(1)},4,Access::Write);
            const auto found=enabled.find(d(0));memory.store(GuestAddress{arg(1)},32,found!=enabled.end() && found->second?1U:0U);return finish(0);
        }
        if(base=="RasGetAutodialParam" || base=="RasSetAutodialParam"){
            // (dwKey, lpvValue, lpdwcbValue｜dwcbValue)：RASADP_DisableConnectionQuery 0、LoginSessionDisable 1、SavedAddressesLimit 2、
            // FailedConnectionTimeout 3、ConnectionQueryTimeout 4；都是 DWORD。
            constexpr std::array<std::uint32_t,5> defaults{0,0,100,5,60};
            if(d(0)>=defaults.size() || !arg(1))return finish(invalid_parameter);
            const std::lock_guard lock(ras_guard);auto& parameters=ras_states[this].autodial_parameters;
            if(base=="RasSetAutodialParam"){if(d(2)!=4)return finish(invalid_size);parameters[d(0)]=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(1)},32));return finish(0);}
            if(!arg(2))return finish(invalid_parameter);
            const auto capacity=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(2)},32));memory.store(GuestAddress{arg(2)},32,4);
            if(capacity<4)return finish(invalid_size);
            const auto found=parameters.find(d(0));memory.store(GuestAddress{arg(1)},32,found!=parameters.end()?found->second:defaults[d(0)]);return finish(0);
        }
        if(base=="RasConnectionNotification"){
            // (hrasconn, hEvent, dwFlags)：INVALID_HANDLE_VALUE 表示所有連線；沒有連線，事件不會被觸發。
            const auto all=x86_?0xffffffffULL:~0ULL;if(!arg(1))return finish(invalid_parameter);
            return finish(arg(0)==all || (x86_ && d(0)==0xffffffffU)?0U:invalid_handle);
        }
        if(base=="RasDial"){
            // (lpRasDialExtensions, lpszPhonebook, lpRasDialParams, dwNotifierType, lpvNotifier, lphRasConn)
            if(!arg(2) || !arg(5))return finish(invalid_parameter);
            const unsigned unit=x86_?4U:8U;memory.check(GuestAddress{arg(5)},unit,Access::Write);
            if(!memory.load(GuestAddress{arg(2)},32))return finish(invalid_size);
            const auto entry=text(arg(2)+4); // RASDIALPARAMS.szEntryName 緊接 dwSize
            memory.store(GuestAddress{arg(5)},static_cast<std::uint8_t>(unit*8),0);
            return finish(entry.empty()?port_not_available:no_entry);
        }
        if(base=="RasHangUp" || base=="RasGetConnectStatus" || base=="RasGetProjectionInfo" || base=="RasGetConnectionStatistics" || base=="RasGetLinkStatistics" ||
           base=="RasClearConnectionStatistics")
            return finish(invalid_handle);
        // RasGetSubEntryHandle(hrasconn, dwSubEntry, lphrasconn)：沒有任何連線，連線 handle 一律無效。
        if(base=="RasGetSubEntryHandle"){if(!arg(2))return finish(invalid_parameter);memory.check(GuestAddress{arg(2)},x86_?4U:8U,Access::Write);return finish(invalid_handle);}
        if(base=="RasGetCountryInfo"){
            // (lpRasCtryInfo, lpdwSize)：RASCTRYINFO {dwSize, dwCountryID, dwNextCountryID, dwCountryCode, dwCountryNameOffset}（20 位元組）之後接名稱字串，
            // dwCountryNameOffset 自結構開頭起算；dwNextCountryID 為 0 表示最後一筆，以識別碼 1 開始列舉。緩衝區不足時 *lpdwSize 回報所需大小。
            constexpr std::uint32_t header=20,invalid_user_buffer=1784;
            if(!arg(1))return finish(invalid_parameter);if(!arg(0))return finish(invalid_user_buffer);
            const auto capacity=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(1)},32));memory.check(GuestAddress{arg(1)},4,Access::Write);
            if(memory.load(GuestAddress{arg(0)},32)!=header)return finish(invalid_size);
            const auto id=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(0)+4},32));
            const auto& countries=geo::telephony_countries();
            const auto found=std::find_if(countries.begin(),countries.end(),[&](const auto& item){return item.id==id;});
            if(found==countries.end())return finish(invalid_parameter);
            std::vector<std::uint8_t> name;
            if(wide)name=utf16_bytes(found->entry->short_name); // 已含結尾 NUL
            else{const auto bytes=utf16_to_ansi(found->entry->short_name);name.assign(bytes.begin(),bytes.end());name.push_back(0);}
            const auto required=header+static_cast<std::uint32_t>(name.size());
            if(capacity<required){memory.store(GuestAddress{arg(1)},32,required);return finish(buffer_small);}
            memory.check(GuestAddress{arg(0)},required,Access::Write);
            const auto next=found+1==countries.end()?0U:(found+1)->id;
            memory.store(GuestAddress{arg(0)+8},32,next);memory.store(GuestAddress{arg(0)+12},32,found->calling);memory.store(GuestAddress{arg(0)+16},32,header);
            memory.write(GuestAddress{arg(0)+header},name);memory.store(GuestAddress{arg(1)},32,required);return finish(0);
        }
        if(base=="RasGetCredentials"){
            // (lpszPhonebook, lpszEntry, lpCredentials)：RASCREDENTIALS 的 dwSize 必須是結構大小（A 540、W 1068 位元組，x86／x64 相同）。電話簿是空的，指名的項目不存在。
            if(!arg(2))return finish(invalid_parameter);
            if(memory.load(GuestAddress{arg(2)},32)!=(wide?1068U:540U))return finish(invalid_size);
            if(text(arg(1)).empty())return finish(invalid_parameter);
            return finish(no_entry);
        }
        if(base=="RasGetSubEntryProperties"){
            // (lpszPhonebook, lpszEntry, dwSubEntry, lpRasSubEntry, lpdwcb, lpbDeviceConfig, lpcbDeviceConfig)：lpRasSubEntry 非 NULL 時 lpdwcb 必填。
            if(arg(3) && !arg(4))return finish(invalid_parameter);
            if(arg(3) && !memory.load(GuestAddress{arg(3)},32))return finish(invalid_size);
            if(text(arg(1)).empty())return finish(invalid_parameter);
            if(arg(6))zero(arg(6));return finish(no_entry);
        }
        if(base=="RasGetErrorString"){
            // (uErrorValue, lpszErrorString, cBufSize)：只接受 RAS 錯誤碼（600～869）。
            const auto code=d(0);if(code<600 || code>869 || !arg(1))return finish(invalid_parameter);
            std::u16string message;
            switch(code){
                case 603:message=u"The caller's buffer is too small.";break;
                case 608:message=u"The device does not exist.";break;
                case 623:message=u"The system could not find the phone book entry for this connection.";break;
                case 632:message=u"An incorrect structure size was detected.";break;
                case 633:message=u"The modem (or other connecting device) is already in use or is not configured properly.";break;
                case 668:message=u"The connection was terminated.";break;
                case 678:message=u"There was no answer.";break;
                case 691:message=u"Access was denied because the user name and/or password was invalid on the domain.";break;
                case 711:message=u"The Remote Access Connection Manager service could not start.";break;
                case 718:message=u"The connection was terminated because the remote computer did not respond in a timely manner.";break;
                default:message=u"Remote Access error "+utf8_to_utf16(std::to_string(code))+u".";break;
            }
            if(message.size()+1>d(2))return finish(buffer_small);
            if(wide)memory.write(GuestAddress{arg(1)},utf16_bytes(message));
            else{const auto narrow=utf16_to_utf8(message);std::vector<std::uint8_t> bytes(narrow.begin(),narrow.end());bytes.push_back(0);memory.write(GuestAddress{arg(1)},bytes);}
            return finish(0);
        }
        if(base=="RasValidateEntryName")return finish(valid_name(text(arg(1)))?0U:invalid_name); // (lpszPhonebook, lpszEntry)：電話簿是空的，不會重複
        if(base=="RasGetEntryProperties"){
            // (lpszPhonebook, lpszEntry, lpRasEntry, lpdwEntryInfoSize, lpbDeviceInfo, lpdwDeviceInfoSize)
            if(!arg(3))return finish(invalid_parameter);if(arg(5))zero(arg(5));return finish(no_entry);
        }
        if(base=="RasSetEntryProperties" || base=="RasSetSubEntryProperties"){
            // (lpszPhonebook, lpszEntry, [dwSubEntry,] lpRasEntry, dwEntryInfoSize, …)：項目必須繫結已安裝的遠端存取裝置。
            const unsigned info=base=="RasSetSubEntryProperties"?3U:2U;
            if(!arg(info) || !d(info+1))return finish(invalid_parameter);if(!valid_name(text(arg(1))))return finish(invalid_name);
            if(memory.load(GuestAddress{arg(info)},32)>d(info+1))return finish(invalid_size);
            return finish(base=="RasSetSubEntryProperties"?no_entry:device_missing);
        }
        // RasCreatePhonebookEntry(hwnd, lpszPhonebook)：精靈第一步即需要選擇裝置。
        if(base=="RasCreatePhonebookEntry")return finish(device_missing);
        if(base=="RasEditPhonebookEntry" || base=="RasDeleteEntry" || base=="RasDeleteSubEntry" || base=="RasRenameEntry" || base=="RasSetCredentials" || base=="RasSetCustomAuthData"){
            // 第二個參數是項目名稱（RasEditPhonebookEntry 為第三個）；RasRenameEntry 另檢查新名稱。
            const auto entry=text(arg(base=="RasEditPhonebookEntry"?2U:1U));if(entry.empty())return finish(invalid_parameter);
            if(base=="RasRenameEntry" && !valid_name(text(arg(2))))return finish(invalid_name);
            return finish(no_entry);
        }
        if(base=="RasGetEntryDialParams" || base=="RasSetEntryDialParams"){
            // (lpszPhonebook, lpRasDialParams, lpfPassword｜fRemovePassword)
            if(!arg(1))return finish(invalid_parameter);if(!memory.load(GuestAddress{arg(1)},32))return finish(invalid_size);
            if(base=="RasGetEntryDialParams" && arg(2))zero(arg(2));return finish(no_entry);
        }
        return finish(120); // 描述項有登記但未列於上方（不應發生）：ERROR_CALL_NOT_IMPLEMENTED
    }catch(const MemoryFault&){return finish(invalid_parameter);}
}
// rasdlg.dll 的遠端存取對話框（rasdlg.h）：RasPhonebookDlg、RasEntryDlg、RasDialDlg（A／W）。沿用上方的沙盒狀態（沒有撥號／VPN 裝置、電話簿是空的），
// 結果以 BOOL 回傳，錯誤碼寫入結構的 dwError（使用者取消為 0）：
// - RasDialDlg 與 RasEntryDlg 編輯／複製指名的項目不存在：ERROR_CANNOT_FIND_PHONEBOOK_ENTRY（623）；沒有項目名稱為 ERROR_INVALID_PARAMETER；
// - RasEntryDlg 的建立精靈（RASEDFLAG_NewEntry 2、NewPhoneEntry 0x10、NewTunnelEntry 0x20、NewDirectEntry 0x40、NewBroadbandEntry 0x80）與內送連線
//   （RASEDFLAG_IncomingConnection 0x400）需要先選擇裝置：ERROR_DEVICE_DOES_NOT_EXIST（608，與 RasCreatePhonebookEntry 相同）；
// - RasPhonebookDlg 的 lpszEntry 只是初始標示的項目（不存在時改標示第一個項目，不算錯誤）：以訊息方塊說明電話簿沒有項目，使用者關閉後回 FALSE、dwError 0。
// 結構以 4 位元組封裝（pshpack4），dwSize 必須相符（否則 ERROR_INVALID_SIZE 632）：RASPBDLG x64 60／x86 40、RASENTRYDLGW x64 560／x86 548
//（A 304／292）、RASDIALDLG x64 48／x86 36；hwndOwner 在位移 4。lpInfo 為 NULL 時回 FALSE、GetLastError＝ERROR_INVALID_PARAMETER。
if(service.family=="rasdlg.dll"){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;
    const bool wide=symbol.ends_with('W');const auto base=symbol.substr(0,symbol.size()-1);
    const bool phonebook=base=="RasPhonebookDlg",entry_dialog=base=="RasEntryDlg";
    const auto info=arg(phonebook || entry_dialog?2:3);
    const unsigned size=phonebook?(x86_?40U:60U):entry_dialog?(x86_?(wide?548U:292U):(wide?560U:304U)):(x86_?36U:48U);
    const unsigned error_at=phonebook?(x86_?28U:40U):entry_dialog?size-(x86_?12U:20U):(x86_?24U:28U);
    const auto reply=[&](std::uint32_t error){memory.store(GuestAddress{info+error_at},32,error);arg.return_to(state,0);return std::optional<std::uint32_t>{};};
    std::uint64_t owner=0;
    if(!service_callback::completed(this,threads_.current,service.symbol,state)){
        if(!info){last_error_=87;arg.return_to(state,0);return std::nullopt;}
        try{
            memory.check(GuestAddress{info},size,Access::Write);
            if(memory.load(GuestAddress{info},32)!=size)return reply(632); // ERROR_INVALID_SIZE
            owner=memory.load(GuestAddress{info+4},x86_?32:64);if(!dialog_owner(owner).has_value())return reply(1400);
            if(!phonebook){
                constexpr std::uint32_t new_entry_flags=0x2U|0x10U|0x20U|0x40U|0x80U|0x400U; // 建立精靈與內送連線（lpszEntry 只是預設名稱）
                if(entry_dialog && (static_cast<std::uint32_t>(memory.load(GuestAddress{info+(x86_?8U:12U)},32))&new_entry_flags))return reply(608);
                const auto entry=!arg(1)?std::u16string{}:wide?read_utf16_truncated(memory,GuestAddress{arg(1)},1024):ansi_to_utf16_lossy(read_ansi(memory,arg(1),1024));
                if(entry.size()>256)return reply(123); // ERROR_INVALID_NAME
                return reply(entry.empty()?87U:623U);
            }
            if(!native_gui_)return reply(50); // 沒有互動桌面時無法顯示電話簿
        }catch(const MemoryFault&){last_error_=998;arg.return_to(state,0);return std::nullopt;}
        catch(const HostCallFault&){return reply(87);}
    }
    return nested_continuation(state,memory,service.symbol,[this,service,info,error_at](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);std::uint32_t error=0;
        try{
            GuestScratch scratch(*this,m,s);
            const auto owner=dialog_owner(m.load(GuestAddress{info+4},x86_?32:64)).value_or(0);
            const auto text=scratch.text(u"電話簿沒有任何項目。\n\n這台電腦沒有可用的撥號或 VPN 裝置，無法建立新的連線項目。"),caption=scratch.text(u"網路連線");
            if(!text || !caption)error=8;
            else (void)co_await service_callback::call_value(resolve("user32.dll","MessageBoxW").value,{owner,text,caption,0x40U}); // MB_OK｜MB_ICONINFORMATION
            m.store(GuestAddress{info+error_at},32,error);
        }catch(const MemoryFault&){last_error_=998;}
        call.return_to(s,0);co_return std::nullopt;
    });
}
