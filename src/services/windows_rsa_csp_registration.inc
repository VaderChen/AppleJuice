        // rsabase 與 rsaenh 共用能實際建立的提供者與類型目錄。
        constexpr std::uint64_t machine=0x80000002U;
        const std::u16string base=u"Software\\Microsoft\\Cryptography\\Defaults\\";
        const auto image=std::u16string(windows_system_directory)+u"\\rsaenh.dll";
        const auto number_value=[](std::u16string name,std::uint32_t data){
            return RegistryValue{4,{static_cast<std::uint8_t>(data),static_cast<std::uint8_t>(data>>8),
                                    static_cast<std::uint8_t>(data>>16),static_cast<std::uint8_t>(data>>24)},std::move(name)};
        };
        for(const auto& provider:legacy_crypto::providers){
            const auto provider_name=utf8_to_utf16(provider.name);
            auto result=apply_key(machine,base+u"Provider\\"+provider_name,{text_value(u"Image Path",image),
                number_value(u"Type",provider.type),number_value(u"SigInFile",0)},Ownership::FirstValue);
            if(result.error)return done(result.error);
            if(legacy_crypto::provider(provider.type)!=&provider)continue;
            char digits[12];
            std::snprintf(digits,sizeof digits,"%03u",provider.type);
            result=apply_key(machine,base+u"Provider Types\\Type "+utf8_to_utf16(digits),
                {text_value(u"Name",provider_name),text_value(u"TypeName",utf8_to_utf16(provider.description))},Ownership::FirstValue);
            if(result.error)return done(result.error);
        }
