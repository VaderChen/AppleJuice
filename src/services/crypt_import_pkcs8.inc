// crypt32 的 CryptImportPKCS8（由 windows_crypto.cpp 的 invoke_crypto 引入）。
// (CRYPT_PKCS8_IMPORT_PARAMS sImportParams, DWORD dwFlags, HCRYPTPROV* phCryptProv, void* pvAuxInfo)：把 PKCS #8 私鑰匯入 CSP。
// - sImportParams 以值傳遞：{CRYPT_DIGEST_BLOB PrivateKey, pResolvehCryptProvFunc, pVoidResolveFunc, pDecryptPrivateKeyFunc, pVoidDecryptFunc}
//   （x86 24 位元組直接放在堆疊，x64 48 位元組由呼叫端配置後傳指標）。描述元 {5, wide 0x2, aggregate 0x1}：x86 以 16＋8 位元組兩個參數槽
//   涵蓋整個結構，其後是 dwFlags、phCryptProv、pvAuxInfo；x64 只用前四個參數暫存器。
// - 私鑰先以 CryptDecodeObjectEx(PKCS_PRIVATE_KEY_INFO) 解碼；不是明文 PrivateKeyInfo 而有 pDecryptPrivateKeyFunc 時，以
//   PKCS_ENCRYPTED_PRIVATE_KEY_INFO 解出加密演算法與密文，交給回呼解密（先問大小再取資料）後再解碼。
// - 只支援 RSA（1.2.840.113549.1.1.1），其他演算法回 ERROR_UNSUPPORTED_TYPE。屬性含金鑰用法（2.5.29.15）且只允許簽章時以
//   CALG_RSA_SIGN 匯入，否則 CALG_RSA_KEYX。
// - 提供者：有 pResolvehCryptProvFunc 時由回呼依 CRYPT_PRIVATE_KEY_INFO 決定；沒有時取得預設 RSA 提供者的暫時金鑰集
//   （CRYPT_VERIFYCONTEXT，不會覆寫使用者既有容器的金鑰）。dwFlags 只接受 CRYPT_EXPORTABLE 與 CRYPT_USER_PROTECTED（其他位元回 NTE_BAD_FLAGS）；
//   引擎沒有金鑰使用提示介面，CRYPT_USER_PROTECTED 不傳給 CryptImportKey（沒有作用），CRYPT_EXPORTABLE 照傳。
// - phCryptProv 不是 NULL 時交回提供者控制代碼（由呼叫端 CryptReleaseContext），否則匯入後釋放；失敗時一律釋放。pvAuxInfo 必須為 NULL。
if(symbol=="CryptImportPKCS8"){
    return nested_continuation(state,memory,"CryptImportPKCS8",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
        const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
        const auto api=[&](std::string_view dll,std::string_view name){return resolve(dll,name).value;};
        const auto params=call(0);const auto flags=static_cast<std::uint32_t>(call(x86_?2:1));
        const auto out=call(x86_?3:2),aux=call(x86_?4:3);
        if(!params || aux){last_error_=87;co_return finish(0);}
        if(flags&~0x3U){last_error_=0x80090009U;co_return finish(0);} // NTE_BAD_FLAGS
        if(out)m.check(GuestAddress{out},unit,Access::Write);
        const auto key_size=static_cast<std::uint32_t>(m.load(GuestAddress{params},32));const auto key_data=m.load(GuestAddress{params+unit},bits);
        const auto resolver=m.load(GuestAddress{params+2*unit},bits),resolver_data=m.load(GuestAddress{params+3*unit},bits);
        const auto decryptor=m.load(GuestAddress{params+4*unit},bits),decryptor_data=m.load(GuestAddress{params+5*unit},bits);
        if(!key_size || !key_data || key_size>(1U<<20)){last_error_=87;co_return finish(0);}
        GuestScratch scratch(*this,m,s);const auto cells=scratch.allocate(4*unit+8);if(!cells){last_error_=8;co_return finish(0);}
        m.fill(GuestAddress{cells},0,4*unit+8);
        const auto info_cell=cells,blob_cell=cells+unit,provider_cell=cells+2*unit,key_cell=cells+3*unit,size_cell=cells+4*unit;
        // 以 CRYPT_DECODE_ALLOC_FLAG 解碼；結果以 LocalFree 釋放。
        const auto decode=[&](std::uint32_t type,std::uint64_t data,std::uint32_t size,std::uint64_t cell)->service_callback::Task<bool>{
            m.store(GuestAddress{cell},bits,0);m.store(GuestAddress{size_cell},32,0);
            co_return (co_await service_callback::call(api("crypt32.dll","CryptDecodeObjectEx"),{0x10001U,type,data,size,0x8000U,0,cell,size_cell}))!=0;};
        std::vector<std::uint64_t> owned; // LocalFree 的配置
        std::uint64_t clear_text=0;std::uint32_t clear_size=0;
        const auto release_all=[&]()->service_callback::Task<std::uint32_t>{
            const auto error=last_error_;
            if(clear_text){m.fill(GuestAddress{clear_text},0,clear_size);(void)co_await service_callback::call(api("kernel32.dll","LocalFree"),{clear_text});clear_text=0;}
            for(const auto block:owned)(void)co_await service_callback::call(api("kernel32.dll","LocalFree"),{block});
            owned.clear();last_error_=error;co_return 0;};
        bool decoded=co_await decode(44,key_data,key_size,info_cell);
        if(!decoded && decryptor){
            const auto first_error=last_error_;
            if(!(co_await decode(45,key_data,key_size,blob_cell))){last_error_=first_error;co_return finish(0);}
            const auto encrypted=m.load(GuestAddress{blob_cell},bits);owned.push_back(encrypted);
            // PCRYPT_DECRYPT_PRIVATE_KEY_FUNC(Algorithm, EncryptedPrivateKey, pbClearTextKey, pcbClearTextKey, pVoidDecryptFunc)：
            // 兩個結構以值傳遞（x86 展開在堆疊、x64 傳複本指標；解碼結果之後不再使用，可直接當作複本）。
            const auto decrypt=[&](std::uint64_t buffer)->service_callback::Task<bool>{
                std::vector<std::uint64_t> arguments;
                if(x86_){for(unsigned i=0;i<5;++i)arguments.push_back(m.load(GuestAddress{encrypted+i*unit},32));}
                else{arguments.push_back(encrypted);arguments.push_back(encrypted+3*unit);}
                arguments.push_back(buffer);arguments.push_back(size_cell);arguments.push_back(decryptor_data);
                co_return (co_await service_callback::call(decryptor,std::move(arguments)))!=0;};
            m.store(GuestAddress{size_cell},32,0);
            if(!(co_await decrypt(0))){(void)co_await release_all();co_return finish(0);}
            clear_size=static_cast<std::uint32_t>(m.load(GuestAddress{size_cell},32));
            if(!clear_size || clear_size>(1U<<20)){(void)co_await release_all();last_error_=0x80092002U;co_return finish(0);} // CRYPT_E_BAD_ENCODE
            auto block=co_await service_callback::call_value(api("kernel32.dll","LocalAlloc"),{0x40U,clear_size});if(x86_)block&=UINT32_MAX;
            if(!block){(void)co_await release_all();last_error_=8;co_return finish(0);}
            clear_text=block;m.store(GuestAddress{size_cell},32,clear_size);
            if(!(co_await decrypt(clear_text))){(void)co_await release_all();co_return finish(0);}
            clear_size=std::min<std::uint32_t>(clear_size,static_cast<std::uint32_t>(m.load(GuestAddress{size_cell},32)));
            decoded=co_await decode(44,clear_text,clear_size,info_cell);
        }
        if(!decoded){(void)co_await release_all();co_return finish(0);}
        const auto info=m.load(GuestAddress{info_cell},bits);owned.push_back(info);
        // CRYPT_PRIVATE_KEY_INFO：Version、Algorithm（unit）、PrivateKey（4×unit）、pAttributes（6×unit）。
        const auto oid_at=m.load(GuestAddress{info+unit},bits);
        if(!oid_at || read_ansi(m,oid_at,128)!="1.2.840.113549.1.1.1"){(void)co_await release_all();last_error_=1630;co_return finish(0);} // ERROR_UNSUPPORTED_TYPE
        // 金鑰用法屬性：BIT STRING 第一個內容位元組；只有 digitalSignature／nonRepudiation／keyCertSign／cRLSign 時視為簽章金鑰。
        std::uint32_t algorithm=0xa400U; // CALG_RSA_KEYX
        if(const auto attributes=m.load(GuestAddress{info+6*unit},bits)){
            const auto count=std::min<std::uint64_t>(m.load(GuestAddress{attributes},32),256);const auto list=m.load(GuestAddress{attributes+unit},bits);
            for(std::uint64_t i=0;i<count && list;++i){
                const auto entry=list+i*3*unit;const auto name=m.load(GuestAddress{entry},bits);
                if(!name || read_ansi(m,name,128)!="2.5.29.15" || !m.load(GuestAddress{entry+unit},32))continue;
                const auto value=m.load(GuestAddress{entry+2*unit},bits);const auto size=m.load(GuestAddress{value},32),data=m.load(GuestAddress{value+unit},bits);
                if(size<4 || size>64 || !data)continue;
                std::vector<std::uint8_t> der(static_cast<std::size_t>(size));m.read(GuestAddress{data},der);
                if(der[0]!=0x03 || der[1]<2 || der[1]+2U>der.size())continue;
                const auto usage=der[3];
                if(usage && !(usage&0x38U) && (usage&0xc6U))algorithm=0x2400U; // 沒有 keyEncipherment／dataEncipherment／keyAgreement → CALG_RSA_SIGN
                break;
            }
        }
        // RSAPrivateKey → PRIVATEKEYBLOB（PKCS_RSA_PRIVATE_KEY），再改寫 aiKeyAlg。
        if(!(co_await decode(43,m.load(GuestAddress{info+5*unit},bits),static_cast<std::uint32_t>(m.load(GuestAddress{info+4*unit},32)),blob_cell))){
            (void)co_await release_all();co_return finish(0);}
        const auto private_blob=m.load(GuestAddress{blob_cell},bits);owned.push_back(private_blob);
        const auto private_size=static_cast<std::uint32_t>(m.load(GuestAddress{size_cell},32));
        m.store(GuestAddress{private_blob+4},32,algorithm);
        // 提供者。
        if(resolver){
            // PCRYPT_RESOLVE_HCRYPTPROV_FUNC(pPrivateKeyInfo, phCryptProv, pVoidResolveFunc)
            if(!(co_await service_callback::call(resolver,{info,provider_cell,resolver_data}))){
                const auto error=last_error_;m.fill(GuestAddress{private_blob},0,private_size);(void)co_await release_all();last_error_=error?error:0x80090016U;co_return finish(0);}
        }else if(!(co_await service_callback::call(api("advapi32.dll","CryptAcquireContextW"),{provider_cell,0,0,1,0xf0000000U}))){ // PROV_RSA_FULL、CRYPT_VERIFYCONTEXT
            m.fill(GuestAddress{private_blob},0,private_size);(void)co_await release_all();co_return finish(0);}
        auto provider=m.load(GuestAddress{provider_cell},bits);if(x86_)provider&=UINT32_MAX;
        const bool imported=(co_await service_callback::call(api("advapi32.dll","CryptImportKey"),{provider,private_blob,private_size,0,flags&1U,key_cell}))!=0;
        const auto import_error=last_error_;
        m.fill(GuestAddress{private_blob},0,private_size);
        if(imported)if(const auto key=m.load(GuestAddress{key_cell},bits))(void)co_await service_callback::call(api("advapi32.dll","CryptDestroyKey"),{key});
        if(!imported || !out){if(provider)(void)co_await service_callback::call(api("advapi32.dll","CryptReleaseContext"),{provider,0});}
        else m.store(GuestAddress{out},bits,provider);
        last_error_=import_error;(void)co_await release_all();
        co_return finish(imported?1U:0U);
    });
}
