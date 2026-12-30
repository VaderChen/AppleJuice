        // WTHelperGetFileHandle／GetFileName、WintrustGet／SetRegPolicyFlags 與 TrustIsCertificateSelfSigned。結構編解碼見 certificate_authenticode.inc。
        if(symbol=="WTHelperGetFileHandle" || symbol=="WTHelperGetFileName"){
            // (WINTRUST_DATA*)：dwUnionChoice 為 WTD_CHOICE_FILE（1）時回傳 WINTRUST_FILE_INFO 的 hFile／pcwszFilePath；其他回 INVALID_HANDLE_VALUE／NULL。
            const bool handle=symbol=="WTHelperGetFileHandle";const auto none=handle?(x86_?0xffffffffULL:~0ULL):0ULL;
            if(!arg(0) || load(arg(0),x86_?20:32)!=1)return none;const auto file=load(arg(0),x86_?24:40,bits);if(!file)return none;
            return load(file,handle?2*unit:unit,bits);
        }
        if(symbol=="WintrustGetRegPolicyFlags" || symbol=="WintrustSetRegPolicyFlags"){
            // 軟體發行者信任提供者的 State（DWORD）：HKCU\Software\Microsoft\Windows\CurrentVersion\WinTrust\Trust Providers\Software Publishing；沒有值時為 0。
            GuestScratch scratch(*this,memory,state);const auto key_at=scratch.allocate(unit),value_at=scratch.allocate(4),size_at=scratch.allocate(4);
            const auto subkey=scratch.text(u"Software\\Microsoft\\Windows\\CurrentVersion\\WinTrust\\Trust Providers\\Software Publishing"),name=scratch.text(u"State");
            require(key_at && value_at && size_at && subkey && name,8);const std::uint64_t user=x86_?0x80000001ULL:0xffffffff80000001ULL;
            if(symbol=="WintrustGetRegPolicyFlags"){
                require(arg(0),87);memory.check(GuestAddress{arg(0)},4,Access::Write);put(size_at,0,4);put(value_at,0,0);
                if(nested_service(state,memory,"advapi32.dll","RegGetValueW",{user,subkey,name,0x10,0,value_at,size_at}))put(value_at,0,0);
                put(arg(0),0,load(value_at,0));last_error_=0;return 0;
            }
            if(const auto error=static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll","RegCreateKeyExW",{user,subkey,0,0,0,0x20006,0,key_at,0})))require(false,error);
            const auto key=load(key_at,0,bits);put(value_at,0,static_cast<std::uint32_t>(arg(0)));
            const auto error=static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll","RegSetValueExW",{key,name,0,4,value_at,4}));(void)nested_service(state,memory,"advapi32.dll","RegCloseKey",{key});
            require(!error,error);last_error_=0;return 1;
        }
        if(symbol=="WintrustSetDefaultIncludePEPageHashes"){
            // (BOOL fIncludePEPageHashes)：沒有回傳值；設定本程序 SIP 建立 PE 間接資料時的預設（CryptSIPCreateIndirectData 未指定
            // SPC_INC／SPC_EXC_PE_PAGE_HASHES_FLAG 時採用）。
            wintrust_page_hashes_default_=static_cast<std::uint32_t>(arg(0))!=0;return 0;
        }
        if(symbol=="TrustIsCertificateSelfSigned"){
            // (CERT_CONTEXT*, EncodingType, Flags)：主體與簽發者相同且簽章能以本身公開金鑰驗證。
            require(arg(0),87);const auto encoded=load(arg(0),unit,bits);const auto size=load(arg(0),2*unit);require(encoded && size && size<=1048576,87);
            std::vector<std::uint8_t> der(size);memory.read(GuestAddress{encoded},der);last_error_=0;return certificate_self_signed(der)?1:0;
        }
