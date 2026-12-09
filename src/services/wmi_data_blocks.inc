// WMI 資料區塊的使用者模式入口（advapi32 Wmi*）：對象是 WDM 驅動程式以 IRP_MJ_SYSTEM_CONTROL 登記的資料區塊。沙盒沒有核心驅動程式，
// 也就沒有任何登記的 GUID：開啟與通知登記回 ERROR_WMI_GUID_NOT_FOUND（4200），因此不會發出有效的區塊 handle，
// 其餘入口對任何 handle 回 ERROR_INVALID_HANDLE。回傳值都是 Win32 錯誤碼。
if(name.starts_with("Wmi")){
    const WindowsCall wmi(state,memory,service);
    const auto wmi_done=[&](std::uint32_t value){wmi.return_to(state,value);return std::optional<std::uint32_t>{};};
    try{
        if(name=="WmiOpenBlock"){
            // (GUID* DataBlockGuid, DesiredAccess, WMIHANDLE* DataBlockHandle)
            if(!wmi(0) || !wmi(2))return wmi_done(87);
            memory.check(GuestAddress{wmi(0)},16,Access::Read);memory.check(GuestAddress{wmi(2)},x86_?4:8,Access::Write);memory.store(GuestAddress{wmi(2)},x86_?32:64,0);
            return wmi_done(4200);
        }
        if(name.starts_with("WmiNotificationRegistration")){
            // (GUID* Guid, Enable, DeliveryInfo, DeliveryContext, Flags)：NOTIFICATION_WINDOW_HANDLE 1、CALLBACK_DIRECT 4、TRACE_CONTEXT 8。
            if(!wmi(0))return wmi_done(87);memory.check(GuestAddress{wmi(0)},16,Access::Read);
            const auto flags=static_cast<std::uint32_t>(wmi(4));if(flags&~0xfU)return wmi_done(87);
            if(static_cast<std::uint32_t>(wmi(1)) && !(flags&8U) && !wmi(2))return wmi_done(87);
            return wmi_done(4200);
        }
        if(name.starts_with("WmiMofEnumerateResources")){
            // (MOFHANDLE, ULONG* MofResourceCount, PMOFRESOURCEINFO* MofResourceInfo)：沒有驅動程式登記 MOF 資源，清單為空。
            if(!wmi(1) || !wmi(2))return wmi_done(87);
            memory.check(GuestAddress{wmi(1)},4,Access::Write);memory.check(GuestAddress{wmi(2)},x86_?4:8,Access::Write);
            memory.store(GuestAddress{wmi(1)},32,0);memory.store(GuestAddress{wmi(2)},x86_?32:64,0);return wmi_done(0);
        }
        if(name=="WmiFreeBuffer"){
            // (Buffer)：釋放 WmiMofEnumerateResources 等配置的緩衝區；本模型沒有發出過緩衝區。沒有回傳值。
            return wmi_done(0);
        }
        // WmiCloseBlock(h)、WmiQueryAllData(h, size*, buffer)、WmiQuerySingleInstance(h, name, size*, buffer)、WmiSetSingleInstance(h, name, reserved, size, buffer)、
        // WmiSetSingleItem(h, name, id, reserved, size, buffer)、WmiExecuteMethod(h, name, id, insize, in, outsize*, out)、WmiQueryGuidInformation(h, info*)。
        return wmi_done(6);
    }catch(const MemoryFault&){return wmi_done(998);}
}
