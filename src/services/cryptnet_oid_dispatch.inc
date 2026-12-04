if((symbol=="CryptGetObjectUrl" || symbol=="CryptGetTimeValidObject" || symbol=="CryptFlushTimeValidObject") && arg(0)>65535){
    return nested_continuation(state,memory,symbol,[this,service](GuestState& s,GuestMemory& m)
        ->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);
        const unsigned width=x86_?4U:8U;
        const auto pointer_bits=static_cast<std::uint8_t>(width*8);
        std::vector<std::uint64_t> arguments;
        arguments.reserve(service.arguments);
        for(unsigned i=0;i<service.arguments;++i)arguments.push_back(call(i));
        GuestScratch scratch(*this,m,s);
        std::uint64_t active=0,value=0;
        std::uint32_t error=0;
        try{
            const std::string_view function=service.symbol=="CryptGetObjectUrl"?"UrlDllGetObjectUrl":
                service.symbol=="CryptGetTimeValidObject"?"TimeValidDllGetObject":"TimeValidDllFlushObject";
            const auto name=scratch.allocate(function.size()+1),slots=scratch.allocate(2*width);
            if(!name || !slots)throw CertificateError{8};
            m.write(GuestAddress{name},{reinterpret_cast<const std::uint8_t*>(function.data()),function.size()+1});
            const auto set=nested_service(s,m,"crypt32.dll","CryptInitOIDFunctionSet",{name,0});
            if(!set || !nested_service(s,m,"crypt32.dll","CryptGetOIDFunctionAddress",{set,1,call(0),0,slots,slots+width}))
                throw CertificateError{last_error_};
            active=m.load(GuestAddress{slots+width},pointer_bits);
            const auto procedure=m.load(GuestAddress{slots},pointer_bits);
            value=static_cast<std::uint32_t>(co_await service_callback::call_value(procedure,arguments));
            if(!value)error=last_error_;
        }catch(const CertificateError& failure){error=failure.code;}
        catch(const MemoryFault&){error=87;}
        catch(const std::bad_alloc&){error=8;}
        catch(...){
            if(active)(void)nested_service(s,m,"crypt32.dll","CryptFreeOIDFunctionAddress",{active,0});
            throw;
        }
        if(active)(void)nested_service(s,m,"crypt32.dll","CryptFreeOIDFunctionAddress",{active,0});
        if(error)last_error_=error;
        call.return_to(s,value);
        co_return std::nullopt;
    });
}
