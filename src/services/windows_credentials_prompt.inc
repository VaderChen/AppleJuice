// credui 的主控台提示 CredUICmdLinePromptForCredentialsA/W 與 SSPI 提示 SspiPromptForCredentialsA/W（由 windows_credentials_ui.cpp 的
// invoke_credential_ui 引入）。兩者都在服務續行中組合既有入口，不另建一套認證邏輯：
// - 主控台提示的旗標、快取讀取與保存／確認佇列規則與 CredUIPromptForCredentials 相同（complete_legacy_credential_prompt 共用收尾），
//   輸入改由主控台取得：使用者名稱（已有名稱時直接按 Enter 沿用；KEEP_USERNAME／PASSWORD_ONLY_OK 且已有名稱時不詢問）、
//   密碼（暫時關閉 ENABLE_ECHO_INPUT）與「記住這個密碼」（Y／N，出現條件與對話框的核取方塊相同）。使用者名稱留空或輸入結束視為取消
//   （ERROR_CANCELLED）。標準輸入不是主控台時改以 ReadFile 逐位元組讀一行，標準輸出不是主控台時改以 WriteFile 輸出。
// - SSPI 提示：pInputAuthIdentity 以 SspiEncodeAuthIdentityAsStrings 取出使用者預先填入，CredUIPromptForWindowsCredentials（A 版用 A 版
//   以接受 CREDUI_INFOA）取得認證封裝，CredUnPackAuthenticationBufferW 解出帳密後由 SspiEncodeStringsAsAuthIdentity 建立身分
//   （呼叫端以 SspiFreeAuthIdentity 釋放）。SSPIPFC_NO_CHECKBOX 不顯示保存核取方塊；DO_NOT_SAVE／SAVE_CRED_BY_CALLER 與
//   CREDPROV_DO_NOT_LOAD 符合這裡的行為（認證提供者不保存也不載入）；USE_CREDUIBROKER 沒有獨立的代理程序，與一般提示相同。
if(name.starts_with("CredUICmdLinePromptForCredentials")){
    // (pszTargetName, pContext, dwAuthError, UserName, ulUserBufferSize, pszPassword, ulPasswordBufferSize, pfSave, dwFlags)
    const auto flags=static_cast<std::uint32_t>(arg(8));
    const auto done=[&](std::uint32_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    if(!service_callback::completed(this,threads_.current,service.symbol,state)){
        try{
            constexpr std::uint32_t legacy_known=1U|2U|4U|8U|0x10U|0x40U|0x80U|0x100U|0x200U|0x400U|0x800U|0x1000U|0x4000U|0x20000U|0x40000U|0x80000U|0x100000U;
            if(flags&~legacy_known || ((flags&persist) && (flags&no_persist)) || ((flags&0x80U) && !(flags&generic)) ||
               ((flags&generic) && (flags&0x80000U)) || std::popcount(flags&(8U|0x10U|0x100U))>1)return done(1004);
            if(arg(1) || !arg(0) || !arg(3) || !arg(5) || !static_cast<std::uint32_t>(arg(4)) || !static_cast<std::uint32_t>(arg(6)) ||
               static_cast<std::uint32_t>(arg(4))>65536U || static_cast<std::uint32_t>(arg(6))>65536U)return done(87);
            const auto target=text(arg(0));if(target.empty() || target.size()>((flags&generic)?32767U:337U))return done(87);
            // CREDUI_FLAGS_PASSWORD_ONLY_OK 需要呼叫端已填入使用者名稱（與對話框相同，在讀取已保存認證之前判斷）。
            const auto user=wide?read_utf16(memory,GuestAddress{arg(3)},static_cast<std::uint32_t>(arg(4))):ansi_to_utf16_lossy(read_ansi(memory,arg(3),static_cast<std::uint32_t>(arg(4))));
            if((flags&0x200U) && user.empty())return done(87);
            if(flags&(0x10U|0x100U))return done(50); // 需要憑證／智慧卡供應者，不能把密碼提示冒充該機制。
            if(arg(7))memory.check(GuestAddress{arg(7)},4,Access::Write);
        }catch(const MemoryFault&){return done(998);}
        catch(const HostCallFault&){return done(87);}
        catch(const std::invalid_argument&){return done(87);} // 緩衝區內沒有結尾 NUL
    }
    return nested_continuation(state,memory,service.symbol,[this,service,flags,wide](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);
        const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
        const auto handle=[&](std::uint64_t value){return x86_?value&UINT32_MAX:value;};
        const auto api=[&](std::string_view symbol){return resolve("kernel32.dll",symbol).value;};
        const auto read_text=[&](std::uint64_t at,std::size_t limit)->std::u16string{
            if(wide)return read_utf16(m,GuestAddress{at},limit);
            auto raw=read_ansi(m,at,limit);auto text=ansi_to_utf16_lossy(raw);OPENSSL_cleanse(raw.data(),raw.capacity());return text;}; // ANSI 原文（可能是密碼）用完即清除
        GuestScratch scratch(*this,m,s);
        GuiCredentialPrompt prompt;prompt.flags=flags;prompt.legacy=true;prompt.wide=wide;
        std::u16string user,password;bool save=false;std::uint32_t result=0;std::exception_ptr escaped;
        constexpr std::uint32_t line_chars=1024;std::uint64_t line=0;
        try{
            prompt.target=read_text(call(0),32767);
            prompt.user_output=call(3);prompt.user_capacity=static_cast<std::uint32_t>(call(4));
            prompt.password_output=call(5);prompt.password_capacity=static_cast<std::uint32_t>(call(6));
            prompt.save=call(7);prompt.user_sid=private_key_context().user_sid;
            user=read_text(prompt.user_output,prompt.user_capacity);password=read_text(prompt.password_output,prompt.password_capacity);
            const bool checkbox=!(flags&persist) && (!(flags&no_persist) || (flags&show_save));
            const bool initial=prompt.save && m.load(GuestAddress{prompt.save},32)!=0;
            prompt.initial_save=(flags&persist) || (checkbox && initial);save=prompt.initial_save;
            bool cached_only=false;
            if(!(flags&no_persist) && runtime_.network.external_io){
                auto cached=stored_credential(private_key_context(prompt.user_sid),credential_name(prompt.target,(flags&generic)!=0));
                if(cached && user.empty()){user=cached->user;replace_secret(password,cached->password);}
                // 與對話框相同：一般認證已保存、未要求一律詢問且沒有上次錯誤時，直接交回已保存的認證。
                struct WipeCached {std::optional<Credential>& value;~WipeCached(){if(value)OPENSSL_cleanse(value->password.data(),value->password.capacity()*sizeof(char16_t));}} wipe_cached{cached};
                if(cached && (flags&generic) && !(flags&0x80U) && !call(2) && user==cached->user){
                    replace_secret(password,cached->password);
                    const auto user_bytes=credential_text(user,wide);const SecretBytes secret{credential_text(password,wide)};const auto& password_bytes=secret.bytes;const unsigned char_unit=wide?2U:1U;
                    if(user_bytes.size()/char_unit>prompt.user_capacity || password_bytes.size()/char_unit>prompt.password_capacity)throw CredentialFailure{122};
                    m.check(GuestAddress{prompt.user_output},user_bytes.size(),Access::Write);m.check(GuestAddress{prompt.password_output},password_bytes.size(),Access::Write);
                    m.write(GuestAddress{prompt.user_output},user_bytes);m.write(GuestAddress{prompt.password_output},password_bytes);
                    if(prompt.save)m.store(GuestAddress{prompt.save},32,1);
                    cached_only=true;
                }
            }
            if(!cached_only){
                const auto input=handle(co_await service_callback::call_value(api("GetStdHandle"),{0xfffffff6U})); // STD_INPUT_HANDLE
                const auto output=handle(co_await service_callback::call_value(api("GetStdHandle"),{0xfffffff5U})); // STD_OUTPUT_HANDLE
                const auto slots=scratch.allocate(16);line=scratch.allocate(std::size_t{line_chars}*2);if(!slots || !line)throw std::bad_alloc{};
                // 一次一個步驟：輸出提示、讀一行、處理。密碼步驟關閉回顯，之後補一個換行。
                enum class Step {User,Password,Save,Finish,Done};
                // KEEP_USERNAME（0x100000）與 PASSWORD_ONLY_OK（0x200）不允許輸入使用者名稱（對話框的名稱欄位為唯讀）。
                const bool keep_user=(flags&(0x100000U|0x200U))!=0;
                Step step=keep_user?Step::Password:Step::User;bool newline=false,cancelled=false;
                std::u16string prefix;
                if(const auto error=static_cast<std::uint32_t>(call(2)))prefix=u"上次輸入的認證無法使用（錯誤碼 "+utf8_to_utf16_lossy(std::to_string(error))+u"）。\r\n";
                while(step!=Step::Done){
                    std::u16string message=std::move(prefix);prefix.clear();
                    if(newline){message.insert(0,u"\r\n");newline=false;}
                    const bool echo=step!=Step::Password;
                    if(step==Step::User)message+=u"請輸入「"+prompt.target+u"」的使用者名稱"+(user.empty()?std::u16string(u"："):u"［"+user+u"］：");
                    else if(step==Step::Password)message+=u"請輸入「"+user+u"」連線到「"+prompt.target+u"」的密碼：";
                    else if(step==Step::Save)message+=u"要記住這個密碼嗎？(Y/N) ";
                    if(!message.empty()){
                        const auto text_at=scratch.text(message);if(!text_at)throw std::bad_alloc{};
                        m.store(GuestAddress{slots},32,0);
                        if(!(co_await service_callback::call_value(api("WriteConsoleW"),{output,text_at,message.size(),slots,0})&UINT32_MAX)){
                            const auto bytes=utf16_to_ansi(message);const auto data=scratch.allocate(bytes.size()+1);if(!data)throw std::bad_alloc{};
                            m.write(GuestAddress{data},std::span(reinterpret_cast<const std::uint8_t*>(bytes.data()),bytes.size()));
                            (void)co_await service_callback::call_value(api("WriteFile"),{output,data,bytes.size(),slots,0});
                        }
                    }
                    if(step==Step::Finish){step=Step::Done;break;}
                    // 讀一行：主控台用 ReadConsoleW（密碼時暫時去掉 ENABLE_ECHO_INPUT），否則 ReadFile 逐位元組讀到 '\n'。
                    std::u16string entry;bool ended=false;
                    m.store(GuestAddress{slots+4},32,0);
                    const bool console=(co_await service_callback::call_value(api("GetConsoleMode"),{input,slots+4})&UINT32_MAX)!=0;
                    const auto mode=static_cast<std::uint32_t>(m.load(GuestAddress{slots+4},32));
                    if(console){
                        if(!echo)(void)co_await service_callback::call_value(api("SetConsoleMode"),{input,mode&~4U});
                        m.store(GuestAddress{slots+8},32,0);
                        const bool read=(co_await service_callback::call_value(api("ReadConsoleW"),{input,line,line_chars,slots+8,0})&UINT32_MAX)!=0;
                        if(!echo)(void)co_await service_callback::call_value(api("SetConsoleMode"),{input,mode});
                        const auto count=std::min<std::uint32_t>(static_cast<std::uint32_t>(m.load(GuestAddress{slots+8},32)),line_chars);
                        if(!read || !count)ended=true;else entry=read_utf16_counted(m,GuestAddress{line},count);
                    }else{
                        std::string bytes;bytes.reserve(line_chars+1); // 預先保留：擴充時不留下未清除的舊緩衝區
                        while(bytes.size()<line_chars){
                            m.store(GuestAddress{slots+8},32,0);
                            const bool read=(co_await service_callback::call_value(api("ReadFile"),{input,line,1,slots+8,0})&UINT32_MAX)!=0;
                            if(!read || !m.load(GuestAddress{slots+8},32)){ended=bytes.empty();break;}
                            const auto c=static_cast<char>(m.load(GuestAddress{line},8));bytes.push_back(c);if(c=='\n')break;
                        }
                        entry=ansi_to_utf16_lossy(bytes);OPENSSL_cleanse(bytes.data(),bytes.capacity());
                    }
                    { std::vector<std::uint8_t> zero(std::size_t{line_chars}*2);m.write(GuestAddress{line},zero); }
                    while(!entry.empty() && (entry.back()==u'\n' || entry.back()==u'\r'))entry.pop_back();
                    if(ended){cancelled=true;break;}
                    if(step==Step::User){
                        if(!entry.empty())user=std::move(entry);
                        if(user.empty()){cancelled=true;break;}
                        step=Step::Password;
                    }else if(step==Step::Password){
                        OPENSSL_cleanse(password.data(),password.capacity()*sizeof(char16_t));password.clear();password.swap(entry);newline=true;
                        step=checkbox?Step::Save:Step::Finish;
                    }else{
                        if(!entry.empty())save=entry.front()==u'Y' || entry.front()==u'y';
                        step=Step::Done;
                    }
                    OPENSSL_cleanse(entry.data(),entry.capacity()*sizeof(char16_t));
                }
                result=cancelled?1223U:complete_legacy_credential_prompt(m,prompt,user,password,save);
            }
        }
        catch(const CredentialFailure& error){result=error.code;}
        catch(const DataProtectionError& error){result=error.code;}
        catch(const MemoryFault&){result=998;}
        catch(const HostCallFault&){result=87;}
        catch(const std::bad_alloc&){result=8;}
        catch(const std::invalid_argument&){result=87;} // 呼叫端緩衝區內沒有結尾 NUL，或 ANSI 轉換失敗
        catch(...){escaped=std::current_exception();}
        OPENSSL_cleanse(password.data(),password.capacity()*sizeof(char16_t));
        if(escaped)std::rethrow_exception(escaped);
        (void)bits;call.return_to(s,result);co_return std::nullopt;
    });
}
if(name.starts_with("SspiPromptForCredentials")){
    // (pszTargetName, pUiInfo, dwAuthError, pszPackage, pInputAuthIdentity, ppAuthIdentity, pfSave, dwFlags)
    const auto flags=static_cast<std::uint32_t>(arg(7));
    const auto done=[&](std::uint32_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    if(!service_callback::completed(this,threads_.current,service.symbol,state)){
        try{
            if(flags&~0xfU)return done(1004); // ERROR_INVALID_FLAGS
            if(!arg(3) || !arg(5))return done(87);
            if(text(arg(3)).empty())return done(87);
            if(arg(0))(void)text(arg(0));
            memory.check(GuestAddress{arg(5)},x86_?4U:8U,Access::Write);
            if(arg(6))memory.check(GuestAddress{arg(6)},4,Access::Write);
        }catch(const MemoryFault&){return done(998);}
        catch(const HostCallFault&){return done(87);}
        catch(const std::invalid_argument&){return done(87);} // 名稱超過讀取上限
    }
    return nested_continuation(state,memory,service.symbol,[this,service,flags,wide](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);
        const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
        const auto handle=[&](std::uint64_t value){return x86_?value&UINT32_MAX:value;};
        const auto entry=[&](std::string_view dll,std::string_view symbol){return resolve(dll,symbol).value;};
        // 與預檢的 text() 使用相同上限，預檢通過的名稱在續行也讀得到。
        const auto read_text=[&](std::uint64_t at){return wide?read_utf16(m,GuestAddress{at},65535):ansi_to_utf16_lossy(read_ansi(m,at,65535));};
        GuestScratch scratch(*this,m,s);
        std::uint32_t result=0;std::exception_ptr escaped;std::uint64_t packed=0,packed_size=0;
        constexpr std::uint32_t field_chars=1024;std::uint64_t fields=0;
        try{
            const auto target=call(0)?read_text(call(0)):std::u16string{},package=read_text(call(3));
            const auto slots=scratch.allocate(64);if(!slots)throw std::bad_alloc{};
            std::vector<std::uint8_t> zero(64);m.write(GuestAddress{slots},zero);
            // 預先填入：輸入身分的使用者與網域（密碼不帶入）。
            std::u16string prefill;
            if(call(4)){
                const auto status=static_cast<std::uint32_t>(co_await service_callback::call_value(entry("secur32.dll","SspiEncodeAuthIdentityAsStrings"),{call(4),slots,slots+8,0}));
                if(status)throw CredentialFailure{status};
                const auto user_at=handle(m.load(GuestAddress{slots},bits)),domain_at=handle(m.load(GuestAddress{slots+8},bits));
                const auto user=user_at?read_utf16(m,GuestAddress{user_at},4096):std::u16string{},domain=domain_at?read_utf16(m,GuestAddress{domain_at},4096):std::u16string{};
                for(const auto at:{user_at,domain_at})if(at)(void)co_await service_callback::call_value(entry("secur32.dll","SspiLocalFree"),{at});
                prefill=domain.empty()?user:domain+u"\\"+user;
            }
            std::uint64_t in_buffer=0,in_size=0;
            if(!prefill.empty()){
                const auto user_text=scratch.text(prefill),empty_text=scratch.text(u"");if(!user_text || !empty_text)throw std::bad_alloc{};
                m.store(GuestAddress{slots+16},32,0);
                (void)co_await service_callback::call_value(entry("credui.dll","CredPackAuthenticationBufferW"),{0,user_text,empty_text,0,slots+16});
                in_size=m.load(GuestAddress{slots+16},32);
                if(in_size && in_size<=65536){
                    in_buffer=scratch.allocate(static_cast<std::size_t>(in_size));if(!in_buffer)throw std::bad_alloc{};
                    if(!(co_await service_callback::call_value(entry("credui.dll","CredPackAuthenticationBufferW"),{0,user_text,empty_text,in_buffer,slots+16})&UINT32_MAX)){in_buffer=0;in_size=0;}
                }else in_size=0;
            }
            // CREDUI_INFO：呼叫端沒有提供時說明目標與安全性套件。
            std::uint64_t info=call(1);
            if(!info){
                const std::uint32_t size=x86_?20U:40U;info=scratch.allocate(size);if(!info)throw std::bad_alloc{};
                std::vector<std::uint8_t> blank(size);m.write(GuestAddress{info},blank);m.store(GuestAddress{info},32,size);
                const std::u16string message=u"請輸入"+(target.empty()?std::u16string{}:u"連線到「"+target+u"」")+u"所用的認證（"+package+u"）。";
                const std::u16string caption=u"Windows 安全性";
                for(const auto& [text_value,offset]:{std::pair{message,2U},std::pair{caption,3U}}){
                    std::uint64_t at=0;
                    if(wide)at=scratch.text(text_value);
                    else{const auto bytes=utf16_to_ansi(text_value);at=scratch.allocate(bytes.size()+1);
                        if(at){std::vector<std::uint8_t> data(bytes.begin(),bytes.end());data.push_back(0);m.write(GuestAddress{at},data);}}
                    if(!at)throw std::bad_alloc{};m.store(GuestAddress{info+offset*unit},bits,at);
                }
            }
            const bool checkbox=!(flags&2U);
            if(checkbox && call(6))m.store(GuestAddress{slots+24},32,m.load(GuestAddress{call(6)},32)?1U:0U);
            m.store(GuestAddress{slots+28},32,0); // 認證套件（Negotiate）
            const auto status=static_cast<std::uint32_t>(co_await service_callback::call_value(entry("credui.dll",wide?"CredUIPromptForWindowsCredentialsW":"CredUIPromptForWindowsCredentialsA"),
                {info,call(2),slots+28,in_buffer,in_size,slots+32,slots+40,slots+24,checkbox?2U:0U})); // CREDUIWIN_CHECKBOX
            if(status)throw CredentialFailure{status};
            packed=handle(m.load(GuestAddress{slots+32},bits));packed_size=m.load(GuestAddress{slots+40},32);
            if(!packed)throw CredentialFailure{13};
            // 解出帳密（使用者、網域、密碼各 1024 字元）。
            fields=scratch.allocate(std::size_t{field_chars}*6);if(!fields)throw std::bad_alloc{};
            for(unsigned i=0;i<3;++i)m.store(GuestAddress{slots+44+i*4},32,field_chars);
            const auto user_at=fields,domain_at=fields+field_chars*2,password_at=fields+field_chars*4;
            if(!(co_await service_callback::call_value(entry("credui.dll","CredUnPackAuthenticationBufferW"),{0,packed,packed_size,user_at,slots+44,domain_at,slots+48,password_at,slots+52})&UINT32_MAX))
                throw CredentialFailure{last_error_?last_error_:13U};
            const bool has_domain=m.load(GuestAddress{domain_at},16)!=0;
            const auto identity_status=static_cast<std::uint32_t>(co_await service_callback::call_value(entry("secur32.dll","SspiEncodeStringsAsAuthIdentity"),
                {user_at,has_domain?domain_at:0,password_at,call(5)}));
            if(identity_status)throw CredentialFailure{identity_status};
            if(checkbox && call(6))m.store(GuestAddress{call(6)},32,m.load(GuestAddress{slots+24},32)?1U:0U);
        }
        catch(const CredentialFailure& error){result=error.code;}
        catch(const MemoryFault&){result=998;}
        catch(const HostCallFault&){result=87;}
        catch(const std::bad_alloc&){result=8;}
        catch(const std::invalid_argument&){result=87;}
        catch(...){escaped=std::current_exception();}
        // 清除並釋放認證封裝與解出的明文。
        if(fields){std::vector<std::uint8_t> wipe(std::size_t{field_chars}*6);m.write(GuestAddress{fields},wipe);}
        if(packed){
            if(packed_size && packed_size<=1024U*1024U){std::vector<std::uint8_t> wipe(static_cast<std::size_t>(packed_size));m.write(GuestAddress{packed},wipe);}
            (void)co_await service_callback::call_value(entry("ole32.dll","CoTaskMemFree"),{packed});
        }
        if(escaped)std::rethrow_exception(escaped);
        call.return_to(s,result);co_return std::nullopt;
    });
}
