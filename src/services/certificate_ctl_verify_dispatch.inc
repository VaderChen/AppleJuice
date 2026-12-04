if(symbol=="CertVerifyCTLUsage"){
    return nested_continuation(state,memory,symbol,[this,service](GuestState& s,GuestMemory& m)
        ->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);
        const unsigned width=x86_?4U:8U;
        const auto pointer_bits=static_cast<std::uint8_t>(8*width);
        const auto status=call(6);
        constexpr std::uint32_t invalid=0x80070057U,no_check=0x80092028U;
        bool writable_status=false;
        std::uint64_t active=0,value=0;
        std::uint32_t error=0;
        const auto release=[&]{
            if(active)(void)nested_service(s,m,"crypt32.dll","CryptFreeOIDFunctionAddress",{std::exchange(active,0),0});
        };
        try{
            if(!status || m.load(GuestAddress{status},32)!=(x86_?28U:48U))throw CertificateError{invalid};
            m.check(GuestAddress{status},x86_?28U:48U,Access::Write);
            writable_status=true;
            if(!call(3))throw CertificateError{invalid};
            const auto count=m.load(GuestAddress{call(3)},32);
            const auto usages=m.load(GuestAddress{call(3)+width},pointer_bits);
            if(count>4096 || (count && !usages))throw CertificateError{invalid};
            const auto oid=count?m.load(GuestAddress{usages},pointer_bits):0;
            if(count && (!oid || read_ansi(m,oid,1024).empty()))throw CertificateError{invalid};
            const std::array arguments{call(0),call(1),call(2),call(3),call(4),call(5),status};
            const auto encoding=static_cast<std::uint32_t>(call(0));
            GuestScratch scratch(*this,m,s);
            static constexpr std::string_view name="CertDllVerifyCTLUsage";
            const auto function=scratch.allocate(name.size()+1),slots=scratch.allocate(2*width);
            if(!function || !slots)throw CertificateError{8};
            m.write(GuestAddress{function},{reinterpret_cast<const std::uint8_t*>(name.data()),name.size()+1});
            const auto set=nested_service(s,m,"crypt32.dll","CryptInitOIDFunctionSet",{function,0});
            if(!set)throw CertificateError{last_error_};
            const auto address_at=slots,handle_at=slots+width;
            bool checked=false;
            if(oid && nested_service(s,m,"crypt32.dll","CryptGetOIDFunctionAddress",
                                       {set,encoding,oid,0,address_at,handle_at})){
                active=m.load(GuestAddress{handle_at},pointer_bits);
                const auto address=m.load(GuestAddress{address_at},pointer_bits);
                m.store(GuestAddress{status+4},32,0);
                last_error_=0;
                value=static_cast<std::uint32_t>(co_await service_callback::call_value(address,{arguments.begin(),arguments.end()}));
                error=value?0:static_cast<std::uint32_t>(m.load(GuestAddress{status+4},32));
                if(!value && !error)error=last_error_?last_error_:no_check;
                release();
                checked=value || error!=no_check;
            }
            m.store(GuestAddress{handle_at},pointer_bits,0);
            while(!checked && nested_service(s,m,"crypt32.dll","CryptGetDefaultOIDFunctionAddress",
                                               {set,encoding,0,0,address_at,handle_at})){
                active=m.load(GuestAddress{handle_at},pointer_bits);
                const auto address=m.load(GuestAddress{address_at},pointer_bits);
                m.store(GuestAddress{status+4},32,0);
                last_error_=0;
                value=static_cast<std::uint32_t>(co_await service_callback::call_value(address,{arguments.begin(),arguments.end()}));
                error=value?0:static_cast<std::uint32_t>(m.load(GuestAddress{status+4},32));
                if(!value && !error)error=last_error_?last_error_:no_check;
                checked=value || error!=no_check;
            }
            // 預設清單的查找會釋放上一個 handle，包括清單用完的情況。
            if(!checked)active=m.load(GuestAddress{handle_at},pointer_bits);
            release();
            if(!checked){
                value=nested_service(s,m,"cryptnet.dll","CertDllVerifyCTLUsage",arguments);
                error=value?0:last_error_;
            }
        }catch(const CertificateError& failure){value=0;error=failure.code;}
        catch(const MemoryFault&){value=0;error=87;}
        catch(const std::bad_alloc&){value=0;error=8;}
        catch(...){release();throw;}
        release();
        if(writable_status)m.store(GuestAddress{status+4},32,error);
        if(error)last_error_=error;
        call.return_to(s,value);
        co_return std::nullopt;
    });
}
