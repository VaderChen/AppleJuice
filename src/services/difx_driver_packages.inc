// difxapi.dll（Driver Install Frameworks）：把驅動程式套件預先安裝到驅動程式存放區、安裝到裝置、解除安裝與查詢存放區路徑。
// 沙盒沒有核心驅動程式，也沒有驅動程式存放區：檢查 INF 路徑與權限後，安裝類回 ERROR_DRIVER_STORE_ADD_FAILED（0xE0000247），
// 查詢與解除安裝回 ERROR_DRIVER_PACKAGE_NOT_IN_STORE（0xE0000302）。回傳值是 Win32 錯誤碼。記錄回呼只登記。
if(service.family=="difxapi.dll"){
    const WindowsCall call(state,memory,service);const auto name=service.symbol;
    const auto done=[&](std::uint64_t value){call.return_to(state,value);return std::optional<std::uint32_t>{};};
    try{
        if(name.find("LogCallback")!=name.npos){
            // (DIFXAPILOGCALLBACK LogCallback, PVOID CallbackContext)：沒有回傳值。
            static std::mutex lock;static std::uint64_t callback=0,context=0;const std::lock_guard guard(lock);callback=call(0);context=call(1);(void)callback;(void)context;return done(0);
        }
        if(!call(0))return done(87);
        const bool wide=name.ends_with('W');
        const auto path=wide?utf16_to_utf8(read_utf16(memory,GuestAddress{call(0)},32768)):ansi_to_utf8(read_ansi(memory,call(0),32768));
        if(path.empty())return done(87);
        if(name.starts_with("DriverPackageGetPath")){
            // (DriverPackageInfPath, pDestInfPath, pNumOfChars)
            if(!call(2))return done(87);memory.check(GuestAddress{call(2)},4,Access::Write);return done(0xe0000302U);
        }
        const auto flags=static_cast<std::uint32_t>(call(1));if(flags&~0x7fU)return done(87); // DRIVER_PACKAGE_REPAIR 1～DRIVER_PACKAGE_DELETE_FILES 0x20 等
        const bool reboot_out=!name.starts_with("DriverPackagePreinstall");
        if(reboot_out && call(3)){memory.check(GuestAddress{call(3)},4,Access::Write);memory.store(GuestAddress{call(3)},32,0);}
        if(name.starts_with("DriverPackageUninstall")){
            initialize_tokens();if(!elevated_administrator(runtime_.token_objects.at(effective_token_id())))return done(5);
            return done(0xe0000302U);
        }
        const auto info=filesystem_.target_information(path);if(info.error)return done(info.error);
        if(info.metadata.attributes&0x10U)return done(2);
        initialize_tokens();if(!elevated_administrator(runtime_.token_objects.at(effective_token_id())))return done(5);
        return done(0xe0000247U);
    }catch(const MemoryFault&){return done(998);}catch(const std::invalid_argument&){return done(123);}
}
