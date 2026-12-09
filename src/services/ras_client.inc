// rasapi32.dll 的遠端存取用戶端（ras.h／raserror.h）。包含於 invoke_compatibility 開頭。
// 沙盒的實際狀態：遠端存取服務可用，但沒有任何撥號／VPN 裝置、電話簿是空的、沒有連線。
// 因此列舉回傳 0 筆；指名電話簿項目的操作回 ERROR_CANNOT_FIND_PHONEBOOK_ENTRY；連線 handle 一律無效；
// 建立項目與撥號因為沒有可繫結的裝置而失敗。自動撥號的開關與參數保存在本程序。
// 限制：RasGetErrorString 只內建常用訊息，其餘錯誤碼給通用訊息；未指名項目的預設屬性查詢（RasGetEntryProperties 的空名稱）未提供。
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
        if(base=="RasHangUp" || base=="RasGetConnectStatus" || base=="RasGetProjectionInfo" || base=="RasGetConnectionStatistics" || base=="RasGetLinkStatistics")
            return finish(invalid_handle);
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
