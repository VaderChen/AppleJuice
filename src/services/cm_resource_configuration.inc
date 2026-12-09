// Configuration Manager 的邏輯組態／資源描述、資源衝突、移除與退出、硬體設定檔旗標與全域狀態（cfgmgr32 與 setupapi 共用；_Ex 變體已在前面
// 驗證 hMachine 並併入基本名稱）。裝置模型：原生橋接的虛擬裝置沒有舊式資源組態（IRQ／I/O／記憶體範圍），也不可移除或退出。
// CONFIGRET：3 INVALID_POINTER、4 INVALID_FLAG、5 INVALID_DEVNODE、6 INVALID_RES_DES、7 INVALID_LOG_CONF、0xB INVALID_RESOURCEID、0xD NO_SUCH_DEVNODE、
// 0xE NO_MORE_LOG_CONF、0x13 FAILURE、0x17 REMOVE_VETOED、0x1A BUFFER_SMALL、0x1E INVALID_DEVICE_ID、0x1F INVALID_DATA、0x25 NO_SUCH_VALUE、
// 0x33 ACCESS_DENIED、0x34 CALL_NOT_IMPLEMENTED、0x39 INVALID_CONFLICT_LIST、0x3A INVALID_INDEX。
{
    const auto dword=[&](unsigned index){return static_cast<std::uint32_t>(arg(index));};
    const auto live_node=[&](std::uint64_t handle)->decltype(&nodes.begin()->second){
        const auto found=nodes.find(static_cast<std::uint32_t>(handle));return found==nodes.end() || found->second.pending_set?nullptr:&found->second;};
    // 沒有衝突的清單：固定的 handle 值，內容為空。
    constexpr std::uint64_t empty_conflict_list=0x43464c31;
    if(name=="CM_Get_First_Log_Conf"){
        // (plcLogConf, dnDevInst, ulFlags)：ulFlags 選擇組態種類 BASIC 0～OVERRIDE 5。裝置沒有任何邏輯組態。
        if(dword(2)>5)return finish(4);if(!live_node(arg(1)))return finish(dword(1)?0xdU:5U);
        if(arg(0)){memory.check(GuestAddress{arg(0)},x86_?4:8,Access::Write);memory.store(GuestAddress{arg(0)},x86_?32:64,0);}
        return finish(0xe);
    }
    if(name=="CM_Add_Empty_Log_Conf"){
        // (plcLogConf, dnDevInst, Priority, ulFlags)：優先權 LCPRI_FORCECONFIG 0～LCPRI_DISABLED 0xFFFF；需要系統管理員權限。
        if(!arg(0))return finish(3);if(dword(3)&~0xfU)return finish(4);if(dword(2)>0xffffU)return finish(0x27);
        if(!live_node(arg(1)))return finish(dword(1)?0xdU:5U);
        // 橋接裝置的資源由宿主管理，不能為它建立強制或開機組態。
        return finish(administrator()?0x13U:0x33U);
    }
    if(name=="CM_Get_Next_Log_Conf" || name=="CM_Free_Log_Conf" || name=="CM_Free_Log_Conf_Handle" || name=="CM_Get_Log_Conf_Priority" || name=="CM_Add_Res_Des"){
        // 沒有任何有效的邏輯組態 handle。
        if(name=="CM_Get_Log_Conf_Priority" && !arg(1))return finish(3);
        if(name=="CM_Add_Res_Des" && (!dword(2) || dword(2)>0x8000U+0xffU))return finish(0xb);
        return finish(7);
    }
    if(name=="CM_Get_Next_Res_Des" || name=="CM_Free_Res_Des" || name=="CM_Free_Res_Des_Handle" || name=="CM_Get_Res_Des_Data" || name=="CM_Get_Res_Des_Data_Size" || name=="CM_Modify_Res_Des"){
        // 沒有任何有效的資源描述 handle。
        if((name=="CM_Get_Next_Res_Des" || name=="CM_Get_Res_Des_Data_Size") && !arg(0))return finish(3);
        if(name=="CM_Get_Res_Des_Data" && !arg(1))return finish(3);
        return finish(6);
    }
    if(name=="CM_Detect_Resource_Conflict"){
        // (dnDevInst, ResourceID, ResourceData, ResourceLen, pbConflictDetected, ulFlags)：虛擬裝置之間沒有資源衝突。
        if(!arg(4) || !arg(2))return finish(3);if(dword(5))return finish(4);if(!dword(1) || dword(1)>0x8000U+0xffU)return finish(0xb);
        if(!live_node(arg(0)))return finish(dword(0)?0xdU:5U);
        memory.check(GuestAddress{arg(4)},4,Access::Write);memory.store(GuestAddress{arg(4)},32,0);return finish(0);
    }
    if(name=="CM_Query_Resource_Conflict_List"){
        // (pclConflictList, dnDevInst, ResourceID, ResourceData, ResourceLen, ulFlags, hMachine)：回傳衝突清單 handle；沒有衝突時清單為空。
        if(!arg(0) || !arg(3))return finish(3);if(dword(5)&~7U)return finish(4);if(!dword(2) || dword(2)>0x8000U+0xffU)return finish(0xb);
        if(!live_node(arg(1)))return finish(dword(1)?0xdU:5U);
        memory.check(GuestAddress{arg(0)},x86_?4:8,Access::Write);memory.store(GuestAddress{arg(0)},x86_?32:64,empty_conflict_list);return finish(0);
    }
    if(name=="CM_Get_Resource_Conflict_Count" || name.starts_with("CM_Get_Resource_Conflict_Details") || name=="CM_Free_Resource_Conflict_Handle"){
        if(arg(0)!=empty_conflict_list)return finish(0x39);
        if(name=="CM_Get_Resource_Conflict_Count"){if(!arg(1))return finish(3);memory.check(GuestAddress{arg(1)},4,Access::Write);memory.store(GuestAddress{arg(1)},32,0);return finish(0);}
        if(name=="CM_Free_Resource_Conflict_Handle")return finish(0);
        return finish(arg(2)?0x3aU:3U); // 清單為空，任何索引都無效
    }
    if(name=="CM_Query_Arbitrator_Free_Data" || name=="CM_Query_Arbitrator_Free_Size"){
        // (pData, DataLen, dnDevInst, ResourceID, ulFlags)／(pulSize, dnDevInst, ResourceID, ulFlags)：查詢仲裁器的可用資源。
        // 虛擬裝置樹沒有資源仲裁器（0x1B CR_NO_ARBITRATOR）。
        const bool size=name.ends_with("_Size");if(!arg(0))return finish(3);
        if(dword(size?3:4)&~1U)return finish(4);if(!dword(size?2:3) || dword(size?2:3)>0x8000U+0xffU)return finish(0xb);
        if(!live_node(arg(size?1:2)))return finish(dword(size?1:2)?0xdU:5U);
        return finish(0x1b);
    }
    if(name=="CM_Get_HW_Prof_FlagsA" || name=="CM_Get_HW_Prof_FlagsW"){
        // (szDevInstName, ulHardwareProfile, pulValue, ulFlags)：裝置在硬體設定檔中的 CSCONFIGFLAG_*。只有一個設定檔（0 表示目前、1 即該設定檔），沒有停用旗標。
        if(!arg(0) || !arg(2))return finish(3);if(dword(3))return finish(4);
        const auto id=folded(read(arg(0)));if(id.empty() || id.size()>=200)return finish(0x1e);
        if(dword(1)>1)return finish(0x23); // CR_NO_MORE_HW_PROFILES
        const bool known=std::any_of(nodes.begin(),nodes.end(),[&](const auto& item){return !item.second.pending_set && folded(item.second.id)==id;});
        if(!known)return finish(0xd);
        memory.check(GuestAddress{arg(2)},4,Access::Write);memory.store(GuestAddress{arg(2)},32,0);return finish(0);
    }
    if(name=="CM_Set_HW_Prof"){
        // (ulHardwareProfile, ulFlags)：切換目前的硬體設定檔，需要系統管理員權限。只有一個設定檔（0 表示目前、1 即該設定檔）。
        if(dword(1))return finish(4);if(!administrator())return finish(0x33);
        return finish(dword(0)>1?0x23U:0U);
    }
    if(name=="CM_Set_HW_Prof_FlagsA" || name=="CM_Set_HW_Prof_FlagsW"){
        // (szDevInstName, ulConfig, ulValue, ulFlags)：設定裝置在硬體設定檔中的 CSCONFIGFLAG_DISABLED 1｜DO_NOT_CREATE 2｜DO_NOT_START 4。
        if(!arg(0))return finish(3);if(dword(3)&~1U)return finish(4);if(dword(2)&~7U)return finish(0x1f);
        const auto id=folded(read(arg(0)));if(id.empty() || id.size()>=200)return finish(0x1e);
        if(dword(1)>1)return finish(0x23);
        const bool known=std::any_of(nodes.begin(),nodes.end(),[&](const auto& item){return !item.second.pending_set && folded(item.second.id)==id;});
        if(!known)return finish(0xd);if(!administrator())return finish(0x33);
        // 橋接裝置沒有宣告 DN_DISABLEABLE，不能在設定檔中停用（CR_NOT_DISABLEABLE）；清除旗標沒有要變更的狀態。
        return finish(dword(2)?40U:0U);
    }
    if(name=="CM_Set_DevNode_Problem"){
        // (dnDevInst, ulProblem, ulFlags)：CM_SET_DEVNODE_PROBLEM_OVERRIDE 1。問題碼由宿主橋接的裝置狀態決定，不能由客體覆寫成另一個值。
        if(dword(2)&~1U)return finish(4);const auto* target=live_node(arg(0));if(!target)return finish(dword(0)?0xdU:5U);
        if(!administrator())return finish(0x33);
        return finish(dword(1)==target->problem?0U:0x13U);
    }
    if(name=="CM_Register_Device_Driver"){
        // (dnDevInst, ulFlags)：CM_REGISTER_DEVICE_DRIVER_DISABLEABLE 1｜REMOVABLE 2；為裝置登記並啟動驅動程式。沙盒不載入核心驅動程式。
        if(dword(1)&~3U)return finish(4);if(!live_node(arg(0)))return finish(dword(0)?0xdU:5U);
        return finish(administrator()?0x13U:0x33U);
    }
    if(name=="CM_Delete_Class_Key"){
        // (ClassGuid, ulFlags)：CM_DELETE_CLASS_ONLY 0（有子機碼時失敗）、CM_DELETE_CLASS_SUBKEYS 1、CM_DELETE_CLASS_INTERFACE 2（DeviceClasses 下的介面類別）。
        if(!arg(0))return finish(3);if(dword(1)>2)return finish(4);
        std::array<std::uint8_t,16> guid{};memory.read(GuestAddress{arg(0)},guid);
        const auto path=folded(std::u16string(1,2)+(dword(1)==2?u"\\system\\currentcontrolset\\control\\deviceclasses\\":u"\\system\\currentcontrolset\\control\\class\\")+guid_name(guid));
        bool exists=false,children=false;
        {
            RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);if(transaction.error)return finish(0x1d);
            exists=runtime_.registry.keys.contains(path);const auto prefix=path+u"\\";
            const auto child=runtime_.registry.keys.lower_bound(prefix);children=child!=runtime_.registry.keys.end() && child->first.starts_with(prefix);
        }
        if(!exists && !children)return finish(46); // CR_NO_SUCH_REGISTRY_KEY
        if(!administrator())return finish(0x33);
        if(dword(1)==0 && children)return finish(0x1d); // CR_REGISTRY_ERROR：只刪類別機碼時不能有子機碼
        return finish(erase_registry_tree(runtime_.registry,registry_file_,path)?0x1dU:0U);
    }
    if(name=="CM_Delete_DevNode_Key"){
        // (dnDevInst, ulHardwareProfile, ulFlags)：CM_REGISTRY_HARDWARE 0（Device Parameters）、CM_REGISTRY_SOFTWARE 1（驅動機碼）；USER 0x100／CONFIG 0x200 的設定檔專屬機碼不存在。
        const auto flags=dword(2);if(flags&~0x301U)return finish(4);
        const auto* target=live_node(arg(0));if(!target)return finish(dword(0)?0xdU:5U);
        if(flags&0x300U)return finish(46);
        if((flags&1U) && target->class_guid.empty())return finish(46);
        if(!administrator())return finish(0x33);
        const auto path=(flags&1U)?device_key_path(*target,true):folded(std::u16string(1,2)+u"\\system\\currentcontrolset\\enum\\"+target->id+u"\\device parameters");
        return finish(erase_registry_tree(runtime_.registry,registry_file_,path)?0x1dU:0U);
    }
    if(name=="CM_Get_Global_State"){
        // (pulState, ulFlags)：CM_GLOBAL_STATE_CAN_DO_UI 1｜SERVICES_AVAILABLE 4。
        if(!arg(0))return finish(3);if(dword(1))return finish(4);
        memory.check(GuestAddress{arg(0)},4,Access::Write);memory.store(GuestAddress{arg(0)},32,5);return finish(0);
    }
    if(name=="CM_Reset_Children_Marks" || name=="CM_Remove_Unmarked_Children"){
        // (dnDevInst, ulFlags)：Windows 95 的列舉器標記機制，NT 系列沒有實作。
        return finish(0x34);
    }
    if(name=="CM_Move_DevNode"){
        // (dnFromDevInst, dnToDevInst, ulFlags)：Windows 2000 起不再支援。
        return finish(0x34);
    }
    if(name=="CM_Query_And_Remove_SubTreeA" || name=="CM_Query_And_Remove_SubTreeW" || name=="CM_Request_Device_EjectA" || name=="CM_Request_Device_EjectW" ||
       name=="CM_Query_Remove_SubTree" || name=="CM_Remove_SubTree"){
        // (dnDevInst, pVetoType, pszVetoName, ulNameLength, ulFlags)；Query_Remove／Remove_SubTree 只有 (dnDevInst, ulFlags)。
        // 需要 SeLoadDriverPrivilege；橋接裝置不可移除，以 PNP_VetoIllegalDeviceRequest（8）否決，否決名稱為裝置執行個體識別碼。
        const bool detailed=name.starts_with("CM_Query_And_Remove") || name.starts_with("CM_Request_Device_Eject");
        if(dword(detailed?4:1)&~7U)return finish(4);
        const auto* target=live_node(arg(0));if(!target)return finish(dword(0)?0xdU:5U);
        if(detailed && arg(2) && !dword(3))return finish(3);
        if(!target->parent)return finish(5); // 根節點不能移除
        if(!administrator())return finish(0x33);
        if(detailed){
            if(arg(1)){memory.check(GuestAddress{arg(1)},4,Access::Write);memory.store(GuestAddress{arg(1)},32,8);}
            if(arg(2)){
                auto veto=target->id;if(veto.size()>=dword(3))veto.resize(dword(3)-1);
                if(wide){memory.check(GuestAddress{arg(2)},(veto.size()+1)*2,Access::Write);for(std::size_t i=0;i<=veto.size();++i)memory.store(GuestAddress{arg(2)+i*2},16,i<veto.size()?veto[i]:0);}
                else{auto bytes=utf16_to_utf8(veto);if(bytes.size()>=dword(3))bytes.resize(dword(3)-1);memory.check(GuestAddress{arg(2)},bytes.size()+1,Access::Write);
                    memory.write(GuestAddress{arg(2)},std::span(reinterpret_cast<const std::uint8_t*>(bytes.data()),bytes.size()));memory.store(GuestAddress{arg(2)+bytes.size()},8,0);}
            }
        }
        return finish(0x17);
    }
    if(name=="CM_Request_Eject_PC"){
        // ()：要求把可攜式電腦從擴充基座退出；這台電腦沒有擴充基座。
        return finish(0x13);
    }
    if(name=="CM_Setup_DevNode"){
        // (dnDevInst, ulFlags)：CM_SETUP_DEVNODE_READY 0、DOWNLOAD 1、WRITELOG 2、PROP_CHANGE 3、DEVNODE_RESET 4、CONFIG 5…；需要系統管理員權限。
        // 存在的裝置已經啟動，重新設定沒有要變更的狀態。
        if(dword(1)>0xfU)return finish(4);const auto* target=live_node(arg(0));if(!target)return finish(dword(0)?0xdU:5U);
        if(!administrator())return finish(0x33);
        return finish(target->present?0U:0xdU);
    }
    if(name=="CM_Run_Detection"){
        // (ulFlags)：CM_DETECT_NEW_PROFILE 1、CM_DETECT_CRASHED 2、CM_DETECT_HWPROF_FIRST_BOOT 4、CM_DETECT_RUN 0x80000000；偵測非隨插即用裝置，需要系統管理員權限。
        // 裝置全部由宿主橋接列舉，沒有可偵測的舊式硬體。
        if(dword(0)&~0x80000007U)return finish(4);
        return finish(administrator()?0U:0x33U);
    }
    if(name=="CM_Get_DevNode_Custom_PropertyA" || name=="CM_Get_DevNode_Custom_PropertyW"){
        // (dnDevInst, pszCustomPropertyName, pulRegDataType, Buffer, pulLength, ulFlags)：裝置硬體機碼下的自訂屬性；橋接裝置沒有自訂屬性。
        if(!arg(1) || !arg(4))return finish(3);if(dword(5)&~1U)return finish(4);
        if(!live_node(arg(0)))return finish(dword(0)?0xdU:5U);
        memory.check(GuestAddress{arg(4)},4,Access::Write);if(!arg(3) && memory.load(GuestAddress{arg(4)},32))return finish(3);
        memory.store(GuestAddress{arg(4)},32,0);return finish(0x25);
    }
}
