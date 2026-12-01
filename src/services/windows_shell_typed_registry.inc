// Shell 的 SRRF 模式欄位與 RegGetValue 的 WOW64 檢視旗標佔用相同位元。
// 先依客體開機模式篩選，再交由目前的登錄檢視處理型別、字串與權限。
if(service.symbol=="SHRegGetBoolValueFromHKCUHKLM"){
    const WindowsCall call(state,memory,service);
    const bool expected=static_cast<std::uint32_t>(call(2))!=0;
    const auto actual=nested_service(state,memory,"shlwapi.dll","SHRegGetBoolUSValueW",{call(0),call(1),0,!expected});
    call.return_to(state,(actual!=0)==expected);
    return std::nullopt;
}
if(service.symbol=="SHRegGetValueA" || service.symbol=="SHRegGetValueW" ||
   service.symbol=="SHRegGetValueFromHKCUHKLM" || service.symbol=="SHRegSetValue"){
    const WindowsCall call(state,memory,service);
    const bool merged=service.symbol=="SHRegGetValueFromHKCUHKLM",setting=service.symbol=="SHRegSetValue";
    const unsigned first=merged?0U:1U;
    const auto key=call(first),label=call(first+1);
    const auto flags=static_cast<std::uint32_t>(call(first+2)),accepted=flags&0xffffU;
    const auto type=call(first+3),data=call(first+4),size=call(first+5);
    const auto capacity=!setting && data && size?memory.load(GuestAddress{size},32):0;
    const auto finish_shell=[&](std::uint32_t status)->std::optional<std::uint32_t>{
        if(status && (flags&0x20000000U) && capacity)memory.fill(GuestAddress{data},0,capacity);
        call.return_to(state,status);
        return std::nullopt;
    };
    if(!accepted || (flags&~0x7007ffffU) || (accepted!=0xffffU && (accepted&~0x7fU)) ||
       (!setting && data && !size))return finish_shell(87);
    const auto modes=(flags>>16)&7U;
    if(modes){
        const auto boot=system_metric(memory,67);
        if(boot>2 || !(modes&(1U<<boot)))return finish_shell(1);
    }
    if(setting){
        if(const auto error=registry_type_status(accepted,static_cast<std::uint32_t>(type),static_cast<std::uint32_t>(size)))
            return finish_shell(error);
        return finish_shell(static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll","RegSetKeyValueW",
            {call(0),key,label,type,data,size})));
    }
    // 本沙箱直接依使用者及 WOW64 檢視存取登錄，沒有 UAC 寫入虛擬化的替代值。
    const auto query=[&](std::uint64_t root){
        return static_cast<std::uint32_t>(nested_service(state,memory,"advapi32.dll",
            service.symbol=="SHRegGetValueA"?"RegGetValueA":"RegGetValueW",
            {root,key,label,flags&0x1000ffffU,type,data,size}));
    };
    auto status=query(merged?0x80000001U:call(0));
    if(merged && (status==2 || status==3))status=query(0x80000002U);
    return finish_shell(status);
}
