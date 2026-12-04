if(symbol=="CertVerifyRevocation"){
    return nested_continuation(state,memory,symbol,[this,service](GuestState& s,GuestMemory& m)
        ->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);
        const std::vector<std::uint64_t> args{call(0),call(1),call(2),call(3),call(4),call(5),call(6)};
        const unsigned width=x86_?4:8;
        const auto pointer_bits=static_cast<std::uint8_t>(width*8);
        std::uint32_t error=0;
        std::uint64_t value=0,active=0;
        try{
            const auto status=call(6);
            if(!status || !call(2) || !call(3))throw CertificateError{rev_invalid};
            const auto size=m.load(GuestAddress{status},32);
            if(size!=16 && size<24)throw CertificateError{rev_invalid};
            const auto reset=[&]{
                for(unsigned offset=4;offset<std::min<std::uint64_t>(size,24);offset+=4)
                    m.store(GuestAddress{status+offset},32,0);
            };
            GuestScratch scratch(*this,m,s);
            constexpr char function[]="CertDllVerifyRevocation",default_oid[]="DEFAULT";
            const auto name=scratch.allocate(sizeof function),oid=scratch.allocate(sizeof default_oid),slots=scratch.allocate(2*width);
            if(!name || !oid || !slots)throw CertificateError{8};
            m.write(GuestAddress{name},{reinterpret_cast<const std::uint8_t*>(function),sizeof function});
            m.write(GuestAddress{oid},{reinterpret_cast<const std::uint8_t*>(default_oid),sizeof default_oid});
            m.store(GuestAddress{slots+width},pointer_bits,0);
            const auto set=nested_service(s,m,"crypt32.dll","CryptInitOIDFunctionSet",{name,0});
            if(!set)throw CertificateError{last_error_};
            const auto encoding=static_cast<std::uint32_t>(call(0));
            bool provider=nested_service(s,m,"crypt32.dll","CryptGetOIDFunctionAddress",{set,encoding,oid,1,slots,slots+width});
            bool installed=provider;
            const auto may_continue=[](std::uint32_t code){
                return !code || code==rev_no_provider || code==rev_unavailable || code==tvo_offline || code==tvo_wrong_issuer;
            };
            const auto builtin=host_service_stub("cryptnet.dll","CertDllVerifyRevocation").value;
            const auto is_builtin=[&](std::uint64_t procedure){
                if(procedure==builtin)return true;
                const auto module=runtime_.modules.find("cryptnet.dll");
                if(module==runtime_.modules.end() || !synthetic_module(module->second))return false;
                const auto* image=module_image(module->second);
                if(!image)return false;
                const auto named=image->export_names.find(function);
                if(named==image->export_names.end())return false;
                const auto entry=image->export_ordinals.find(named->second);
                return entry!=image->export_ordinals.end() && procedure==image->base+entry->second;
            };
            std::array<std::uint8_t,20> builtin_status{};
            const auto status_bytes=std::span(builtin_status).first(size==16?12U:20U);
            std::optional<std::uint32_t> builtin_result;
            std::uint32_t earlier_error=0,earlier_index=0;
            for(;;){
                if(!provider){
                    provider=nested_service(s,m,"crypt32.dll","CryptGetDefaultOIDFunctionAddress",
                        {set,encoding,0,0,slots,slots+width});
                    if(!provider){active=0;break;}
                }
                active=m.load(GuestAddress{slots+width},pointer_bits);
                const auto procedure=m.load(GuestAddress{slots},pointer_bits);
                const bool native=is_builtin(procedure);
                if(native && builtin_result){
                    m.write(GuestAddress{status+4},status_bytes);
                    error=*builtin_result;
                }else{
                    reset();
                    last_error_=0;
                    if(native)value=static_cast<std::uint32_t>(nested_service(s,m,"cryptnet.dll","CertDllVerifyRevocation",args));
                    else value=static_cast<std::uint32_t>(co_await service_callback::call_value(procedure,args));
                    error=value?0:static_cast<std::uint32_t>(m.load(GuestAddress{status+8},32));
                    if(!value && !error)error=last_error_;
                    if(native){
                        builtin_result=error;
                        m.read(GuestAddress{status+4},status_bytes);
                    }
                }
                if(value || !may_continue(error))break;
                if(error==tvo_offline || error==tvo_wrong_issuer){
                    earlier_error=error;
                    earlier_index=static_cast<std::uint32_t>(m.load(GuestAddress{status+4},32));
                }
                if(installed){
                    (void)nested_service(s,m,"crypt32.dll","CryptFreeOIDFunctionAddress",{active,0});
                    m.store(GuestAddress{slots+width},pointer_bits,0);
                    active=0;installed=false;
                }
                provider=false;
            }
            if(!value && may_continue(error)){
                if(builtin_result){
                    // 從預設清單已執行過的內建處理器沿用原結果，避免重新下載同一批清單。
                    m.write(GuestAddress{status+4},status_bytes);
                    error=*builtin_result;
                }else{
                    value=static_cast<std::uint32_t>(nested_service(s,m,"cryptnet.dll","CertDllVerifyRevocation",args));
                    error=value?0:last_error_;
                }
                if(!value && error==rev_unavailable && earlier_error){
                    m.store(GuestAddress{status+4},32,earlier_index);
                    m.store(GuestAddress{status+8},32,earlier_error);
                    error=earlier_error;
                }
            }else if(!value)m.store(GuestAddress{status+8},32,error);
        }catch(const CertificateError& failure){error=failure.code;value=0;}
        catch(const MemoryFault&){error=rev_invalid;value=0;}
        catch(const std::bad_alloc&){error=8;value=0;}
        catch(...){
            if(active)(void)nested_service(s,m,"crypt32.dll","CryptFreeOIDFunctionAddress",{active,0});
            throw;
        }
        if(active)(void)nested_service(s,m,"crypt32.dll","CryptFreeOIDFunctionAddress",{active,0});
        if(!value)last_error_=error?error:rev_unavailable;
        call.return_to(s,value);
        co_return std::nullopt;
    });
}
