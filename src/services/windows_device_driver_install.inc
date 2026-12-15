// newdev：DiInstallDevice、DiRollbackDriver、DiShowUpdateDevice（windows_setupapi.inc 引入）。驅動綁定與 DiInstallDriver 共用 bind_device_driver。
// - DiInstallDevice(hwndParent, DeviceInfoSet, DeviceInfoData, DriverInfoData, Flags, NeedReboot)：在指定裝置安裝指定驅動（SetupDiBuildDriverInfoList／
//   SetupDiEnumDriverInfo 取得的 SP_DRVINFO_DATA，以列舉時的 token 找回）；DriverInfoData 為 NULL 時安裝 driver store 中最符合的驅動
//  （符合等級、日期、版本）。DIIDFLAG_INSTALLNULLDRIVER（4）不使用 DriverInfoData，移除裝置的驅動設定；DIIDFLAG_INSTALLCOPYINFDRIVERS（8）
//   另把套件中 CopyINF 列出的 INF 放入 driver store 並安裝到適用的裝置（失敗不影響主要安裝）；DIIDFLAG_SHOWSEARCHUI（1）與
//   DIIDFLAG_NOFINISHINSTALLUI（2）不改變結果（沒有 finish-install 動作）。
// - DiRollbackDriver(DeviceInfoSet, DeviceInfoData, hwndParent, Flags, NeedReboot)：換回備份驅動（bind_device_driver 記錄）；沒有備份為
//   ERROR_NO_MORE_ITEMS。Flags 為 0 時先以訊息方塊請使用者確認（選「否」為 ERROR_CANCELLED），ROLLBACK_FLAG_NO_UI（1）直接回復。
// - DiShowUpdateDevice(hwndParent, DeviceInfoSet, DeviceInfoData, Flags, NeedReboot)：Flags 必須為 0；以清單對話框列出 driver store 中符合裝置的
//   驅動，選取後安裝，取消為 ERROR_CANCELLED。
// 三者都需要已提升的系統管理員（ERROR_ACCESS_DENIED），32 位元程序為 ERROR_IN_WOW64；不需要重新開機（NeedReboot 寫入 FALSE）。
// 限制：DriverInfoData 為 NULL 且 driver store 沒有符合的驅動時回 ERROR_NO_DRIVER_SELECTED，不開啟「尋找新增硬體」精靈（沒有「從磁片安裝」）；
// 更新驅動程式對話框不搜尋 Windows Update 或其他資料夾。
if(name=="DiInstallDevice" || name=="DiRollbackDriver" || name=="DiShowUpdateDevice"){
    const bool rollback=name=="DiRollbackDriver",install=name=="DiInstallDevice";
    const auto set_handle=rollback?arg(0):arg(1),element=rollback?arg(1):arg(2),owner=rollback?arg(2):arg(0);
    const auto flags=static_cast<std::uint32_t>(install?arg(4):arg(3));const auto reboot=install?arg(5):arg(4);
    if(!service_callback::completed(this,threads_.current,service.symbol,state)){
        try{
            const auto held=configuration.sets.find(set_handle);if(held==configuration.sets.end())return failed(6);
            if(flags&~(install?0xfU:rollback?1U:0U))return failed(1004); // ERROR_INVALID_FLAGS
            const auto device=setup_device_member(configuration,held->second,memory,set_handle,element,x86_);if(!device)return failed(87);
            if(x86_)return failed(0xe0000235U); // ERROR_IN_WOW64
            if(!administrator())return failed(5);
            if(nodes.at(*device).pending_set)return failed(0xe0000208U); // ERROR_DEVINFO_NOT_REGISTERED
            if(reboot)memory.check(GuestAddress{reboot},4,Access::Write);
            if(!dialog_owner(owner).has_value())return failed(1400);
            if(install){
                if(flags&4U){ // DIIDFLAG_INSTALLNULLDRIVER
                    if(const auto error=unbind_device_driver(*device))return failed(error);
                    if(reboot)memory.store(GuestAddress{reboot},32,0);
                    return finish(1);
                }
                const auto& node=nodes.at(*device);const auto hardware=device_ids(node,2),compatible=device_ids(node,3);
                std::optional<driver_store::Model> model;std::u16string matched;
                if(arg(3)){
                    // SP_DRVINFO_DATA_V1／V2（A 或 W）：cbSize、DriverType、Reserved＝列舉時的 token；先找裝置的驅動清單，再找集合的類別清單。
                    const unsigned unit=x86_?4U:8U;const auto size=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(3)},32));
                    bool valid=false;for(const unsigned bytes:{256U,512U}){const auto v1=8+unit+bytes*3;if(size==v1 || size==v1+16)valid=true;}
                    if(!valid)return failed(1784); // ERROR_INVALID_USER_BUFFER
                    const auto type=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(3)+4},32));
                    const auto token=memory.load(GuestAddress{arg(3)+8},static_cast<std::uint8_t>(unit*8));
                    for(const auto key:{std::pair{*device,type},std::pair{0U,type}}){
                        if(model)break;const auto list=held->second.driver_lists.find(key);if(list==held->second.driver_lists.end())continue;
                        if(const auto found=std::find_if(list->second.begin(),list->second.end(),[&](const auto& item){return item.token==token;});found!=list->second.end())model=*found;
                    }
                    if(!model)return failed(87);
                    // 類別清單的驅動不一定符合裝置的 ID（指定安裝）：MatchingDeviceId 取驅動的第一個 ID。
                    if(const auto match=driver_match(*model,hardware,compatible))matched=match->second;else matched=model->ids.front();
                }else{
                    auto candidates=driver_candidates(filesystem_,node);
                    if(candidates.empty())return failed(0xe0000203U); // ERROR_NO_DRIVER_SELECTED
                    model=std::move(candidates.front().model);matched=std::move(candidates.front().matched);
                }
                if(const auto error=bind_device_driver(*device,*model,matched,true))return failed(error);
                if(flags&8U){
                    // DIIDFLAG_INSTALLCOPYINFDRIVERS：套件（DriverStore 副本所在目錄）中 CopyINF 列出的 INF；各自失敗時略過。
                    try{
                        const auto folder=driver_store::parent_of(driver_store::stored_inf(filesystem_,model->filename,false));
                        for(const auto& extra:driver_store::copy_inf_files(driver_store::parse(*driver_store::read_file(filesystem_,model->filename))))
                            try{(void)install_driver_package_on_devices(driver_store::stage_package(filesystem_,folder+u"\\"+extra,0).published,false,true);}
                            catch(const driver_store::Error&){}
                    }catch(const driver_store::Error&){}
                }
                if(reboot)memory.store(GuestAddress{reboot},32,0);
                return finish(1);
            }
            if(rollback){
                if(const auto error=rollback_device_driver(*device,false))return failed(error); // 沒有（有效的）備份驅動
                if(flags&1U){ // ROLLBACK_FLAG_NO_UI
                    if(const auto error=rollback_device_driver(*device,true))return failed(error);
                    if(reboot)memory.store(GuestAddress{reboot},32,0);
                    return finish(1);
                }
            }
            if(!native_gui_)return failed(50); // 沒有互動桌面時無法顯示確認訊息或更新驅動程式對話框
        }catch(const MemoryFault&){return failed(998);}
    }
    return nested_continuation(state,memory,service.symbol,[this,service,set_handle,element,owner,reboot,rollback](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);
        const auto fail=[&](std::uint32_t error){last_error_=error;call.return_to(s,0);return std::optional<std::uint32_t>{};};
        const auto value=[&](std::uint64_t raw){return x86_?raw&UINT32_MAX:raw;};
        // 對話框期間集合或裝置可能已改變：對話框結束後重新取得。
        const auto locate=[&]()->std::optional<std::uint32_t>{
            if(!device_configuration_)return std::nullopt;
            const auto held=device_configuration_->sets.find(set_handle);if(held==device_configuration_->sets.end())return std::nullopt;
            return setup_device_member(*device_configuration_,held->second,m,set_handle,element,x86_);};
        std::uint32_t error=0;
        try{
            GuestScratch scratch(*this,m,s);
            auto device=locate();if(!device)co_return fail(87);
            std::u16string label;{const auto& node=device_configuration_->nodes.at(*device);label=property_text(node,13);if(label.empty())label=property_text(node,1);if(label.empty())label=node.id;}
            if(rollback){
                const auto text=scratch.text(u"要將「"+label+u"」的驅動程式回復為先前安裝的版本嗎？"),caption=scratch.text(u"回復驅動程式");
                if(!text || !caption)co_return fail(8);
                const auto answer=value(co_await service_callback::call_value(resolve("user32.dll","MessageBoxW").value,{dialog_owner(owner).value_or(0),text,caption,0x24U})); // MB_YESNO｜MB_ICONQUESTION
                if(answer!=6)co_return fail(1223); // IDYES 以外：ERROR_CANCELLED
                device=locate();if(!device)co_return fail(87);
                error=rollback_device_driver(*device,true);
            }else{
                auto candidates=driver_candidates(filesystem_,device_configuration_->nodes.at(*device));
                const auto current=bound_inf(runtime_.registry,registry_file_,device_configuration_->nodes.at(*device));
                std::u16string labels;
                for(const auto& item:candidates){
                    std::u16string entry=(item.model.manufacturer.empty()?std::u16string{}:item.model.manufacturer+u"：")+item.model.description;
                    if(item.model.version)entry+=utf8_to_utf16("（版本 "+std::to_string(item.model.version>>48)+"."+std::to_string((item.model.version>>32)&0xffff)+"."+
                        std::to_string((item.model.version>>16)&0xffff)+"."+std::to_string(item.model.version&0xffff)+"）");
                    if(folded(driver_store::leaf_of(item.model.filename))==current)entry+=u"（目前安裝）";
                    labels+=entry;labels.push_back(0);
                }
                if(labels.empty())labels.push_back(0);
                auto prompt=u"選取要為「"+label+u"」安裝的驅動程式。";if(candidates.empty())prompt+=u"（driver store 中沒有適用於此裝置的驅動程式。）";
                const auto title_text=scratch.text(u"更新驅動程式"),prompt_text=scratch.text(prompt),label_text=scratch.text(labels);
                if(!title_text || !prompt_text || !label_text)co_return fail(8);
                const auto index=value(co_await service_callback::call_value(resolve("internal-selection","SelectionDialog").value,
                    {owner,title_text,prompt_text,label_text,candidates.size()}));
                if(index==0 || index>candidates.size())co_return fail(1223); // 取消、關閉或沒有選取：ERROR_CANCELLED
                device=locate();if(!device)co_return fail(87);
                const auto& chosen=candidates[static_cast<std::size_t>(index-1)];
                error=bind_device_driver(*device,chosen.model,chosen.matched,true);
            }
            if(!error && reboot)m.store(GuestAddress{reboot},32,0);
        }catch(const driver_store::Error& failure){error=failure.code;}
        catch(const MemoryFault&){error=998;}
        catch(const std::bad_alloc&){error=8;}
        if(error)co_return fail(error);
        call.return_to(s,1);co_return std::nullopt;
    });
}
