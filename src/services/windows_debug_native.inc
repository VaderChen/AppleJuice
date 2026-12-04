// 包含於 Native 服務的共用參數擷取與 NTSTATUS 錯誤處理範圍。NT debug object 的建立與設定；
// 附加、等待、繼續與 DbgUi* 由 windows_debug_controller.cpp 承接（需要偵錯通道）。
if(name=="NtCreateDebugObject" || name=="ZwCreateDebugObject"){
    // NtCreateDebugObject(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, ULONG Flags)：Flags 只有 DEBUG_KILL_ON_CLOSE（1）。
    if(!call(0))return finish(0xc0000005U);memory.check(GuestAddress{call(0)},unit,Access::Write);
    if(static_cast<std::uint32_t>(call(3))&~1U)return finish(0xc000000dU);
    const auto attr=object_attributes(memory,call(2),x86_,true);
    // 具名 debug object 尚無跨程序 namespace provider，不建立程序私有的假名稱。
    if(attr.root || !attr.name.empty())return finish(0xc00000bbU);
    const auto descriptor=attr.security?object_security_descriptor(security::read_descriptor(memory,attr.security,x86_,true),true,true):synchronization_descriptor(memory,0,false).bytes;
    // GENERIC_READ／WRITE／EXECUTE／ALL 對應 DEBUG_READ_EVENT、DEBUG_PROCESS_ASSIGN、SYNCHRONIZE、DEBUG_ALL_ACCESS。
    const auto access=object_security_access(descriptor,static_cast<std::uint32_t>(call(1)),{0x20001U,0x20002U,0x120000U,0x1f000fU});
    if(access&~0x1f000fU)return finish(0xc0000022U);
    const auto handle=create_debug_object((call(3)&1U)!=0,access,descriptor);
    if(attr.flags&2U)runtime_.handle_flags[handle]=1;
    memory.store(GuestAddress{call(0)},bits,handle);return finish(0);
}
if(name=="NtSetInformationDebugObject" || name=="ZwSetInformationDebugObject"){
    // NtSetInformationDebugObject(handle, class, info, length, ReturnLength)：只有 DebugObjectKillProcessOnExitInformation（1，ULONG 旗標）。
    const auto information=static_cast<std::uint32_t>(call(1)),length=static_cast<std::uint32_t>(call(3));
    if(call(4)){memory.check(GuestAddress{call(4)},4,Access::Write);memory.store(GuestAddress{call(4)},32,0);}
    if(information!=1)return finish(0xc000000dU);
    if(length!=4){if(call(4))memory.store(GuestAddress{call(4)},32,4);return finish(0xc0000004U);}
    memory.check(GuestAddress{call(2)},4,Access::Read);const auto flags=static_cast<std::uint32_t>(memory.load(GuestAddress{call(2)},32));
    std::uint32_t status{};const auto object=debug_object_identity(call(0),4,status);if(!object)return finish(status);
    try{if(const auto error=set_debug_kill_on_close(memory,object,(flags&1U)!=0))return finish(error==5?0xc0000022U:error==8?0xc0000017U:0xc000000dU);}
    catch(const std::bad_alloc&){return finish(0xc0000017U);}
    return finish(0);
}
