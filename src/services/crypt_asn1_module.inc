// crypt32 的 ASN.1 模組輔助（由 windows_crypto.cpp 的 invoke_crypto 引入）：I_CryptInstallAsn1Module、I_CryptUninstallAsn1Module、
// I_CryptGetAsn1Encoder、I_CryptGetAsn1Decoder。編解碼器由客體 msasn1.dll（引擎內建的客體 PE）建立，與 crypt32 一樣每個執行緒各有一組：
// - Install(ASN1module_t, dwFlags, pvReserved)：配置 kernel32 TLS 索引並載入 msasn1；回傳的 HCRYPTASN1MODULE 是 TLS 索引加 1（0 表示失敗）。
// - GetAsn1Encoder／Decoder(hModule)：本執行緒第一次取用時以 ASN1_CreateEncoder／ASN1_CreateDecoder（無緩衝區、無上層）建立並存在 TLS 的
//   兩欄區塊（程序堆積），之後回傳同一個；建立失敗回 NULL。
// - Uninstall(hModule)：關閉所有執行緒為此模組建立的編解碼器、釋放 TLS 與 msasn1 參照，回 TRUE；不明的代碼回 FALSE（ERROR_INVALID_HANDLE）。
// 限制：執行緒結束時不另外回收該執行緒的編解碼器，留待 Uninstall 統一關閉。
if(symbol=="I_CryptInstallAsn1Module" || symbol=="I_CryptUninstallAsn1Module" || symbol=="I_CryptGetAsn1Encoder" || symbol=="I_CryptGetAsn1Decoder"){
    return nested_continuation(state,memory,"CryptAsn1Module",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
        const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
        const auto api=[&](std::string_view dll,std::string_view name){return resolve(dll,name).value;};
        const auto narrow=[&](std::uint64_t value){return x86_?value&UINT32_MAX:value;};
        const auto& symbol=service.symbol;
        GuestScratch scratch(*this,m,s);
        // msasn1 匯出位址（GetProcAddress 以 ANSI 名稱）。
        const auto msasn1=[&](std::uint64_t library,std::string_view name)->service_callback::Task<std::uint64_t>{
            const auto text=scratch.allocate(name.size()+1);if(!text)co_return 0;
            std::vector<std::uint8_t> bytes(name.begin(),name.end());bytes.push_back(0);m.write(GuestAddress{text},bytes);
            co_return narrow(co_await service_callback::call_value(api("kernel32.dll","GetProcAddress"),{library,text}));};
        if(symbol=="I_CryptInstallAsn1Module"){
            const auto module=call(0);if(!module){last_error_=87;co_return finish(0);}
            if(crypt_asn1_modules_.size()>=1024){last_error_=8;co_return finish(0);}
            const auto name=scratch.text(u"msasn1.dll");if(!name){last_error_=8;co_return finish(0);}
            const auto library=narrow(co_await service_callback::call_value(api("kernel32.dll","LoadLibraryW"),{name}));
            if(!library)co_return finish(0); // LoadLibraryW 已設定錯誤碼
            const auto index=static_cast<std::uint32_t>(co_await service_callback::call(api("kernel32.dll","TlsAlloc"),{}));
            if(index==UINT32_MAX){(void)co_await service_callback::call(api("kernel32.dll","FreeLibrary"),{library});last_error_=8;co_return finish(0);}
            CryptAsn1Module record;record.module=module;record.library=library;record.tls=index;
            crypt_asn1_modules_[index+1U]=std::move(record);last_error_=0;co_return finish(index+1U);
        }
        const auto handle=static_cast<std::uint32_t>(call(0));
        auto found=crypt_asn1_modules_.find(handle);
        if(found==crypt_asn1_modules_.end()){last_error_=6;co_return finish(0);}
        const auto module=found->second.module,library=found->second.library;const auto tls=found->second.tls;
        if(symbol=="I_CryptUninstallAsn1Module"){
            auto blocks=std::move(found->second.blocks);crypt_asn1_modules_.erase(found);
            const auto close_encoder=co_await msasn1(library,"ASN1_CloseEncoder"),close_decoder=co_await msasn1(library,"ASN1_CloseDecoder");
            const auto heap=co_await service_callback::call_value(api("kernel32.dll","GetProcessHeap"),{});
            for(const auto block:blocks){
                const auto encoder=m.load(GuestAddress{block},bits),decoder=m.load(GuestAddress{block+unit},bits);
                if(encoder && close_encoder)(void)co_await service_callback::call(close_encoder,{encoder});
                if(decoder && close_decoder)(void)co_await service_callback::call(close_decoder,{decoder});
                (void)co_await service_callback::call(api("kernel32.dll","HeapFree"),{heap,0,block});
            }
            (void)co_await service_callback::call(api("kernel32.dll","TlsFree"),{tls});
            (void)co_await service_callback::call(api("kernel32.dll","FreeLibrary"),{library});
            last_error_=0;co_return finish(1);
        }
        const bool encoder=symbol=="I_CryptGetAsn1Encoder";
        auto block=narrow(co_await service_callback::call_value(api("kernel32.dll","TlsGetValue"),{tls}));
        if(!block){
            const auto heap=co_await service_callback::call_value(api("kernel32.dll","GetProcessHeap"),{});
            block=narrow(co_await service_callback::call_value(api("kernel32.dll","HeapAlloc"),{heap,8,2U*unit})); // HEAP_ZERO_MEMORY
            if(!block){last_error_=8;co_return finish(0);}
            if(!(co_await service_callback::call(api("kernel32.dll","TlsSetValue"),{tls,block}))){
                (void)co_await service_callback::call(api("kernel32.dll","HeapFree"),{heap,0,block});co_return finish(0);}
            if(const auto again=crypt_asn1_modules_.find(handle);again!=crypt_asn1_modules_.end())again->second.blocks.push_back(block);
        }
        const auto slot=block+(encoder?0U:unit);
        if(const auto existing=m.load(GuestAddress{slot},bits))co_return finish(existing);
        const auto create=co_await msasn1(library,encoder?"ASN1_CreateEncoder":"ASN1_CreateDecoder");
        if(!create){last_error_=127;co_return finish(0);}
        const auto cell=scratch.allocate(unit);if(!cell){last_error_=8;co_return finish(0);}
        m.store(GuestAddress{cell},bits,0);
        const auto error=static_cast<std::int32_t>(co_await service_callback::call(create,{module,cell,0,0,0}));
        const auto coder=m.load(GuestAddress{cell},bits);
        if(error<0 || !coder){last_error_=8;co_return finish(0);} // ASN1error_e 負值為錯誤
        if(!crypt_asn1_modules_.contains(handle)){
            // 等待期間模組已解除安裝：關閉剛建立的編解碼器。
            if(const auto close=co_await msasn1(library,encoder?"ASN1_CloseEncoder":"ASN1_CloseDecoder"))(void)co_await service_callback::call(close,{coder});
            last_error_=6;co_return finish(0);
        }
        m.store(GuestAddress{slot},bits,coder);last_error_=0;co_return finish(coder);
    });
}
