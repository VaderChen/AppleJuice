// WMCreateBackupRestorer 的備份還原物件（windows_wmvcore.cpp 的 invoke_wmvcore 內含入）：版面 [IWMLicenseBackup, IWMLicenseRestore,
// IWMBackupRestoreProps]，三者以 QueryInterface 互相取得。屬性只接受字串（官方文件：SetProp 只接受 WMT_TYPE_STRING），預先定義的
// 名稱為 BackupPath 與 RestorePath（名稱比對不分大小寫）；GetPropCount／GetPropByIndex／GetPropByName 原本未實作（E_NOTIMPL），這裡
// 一併提供讀回。BackupLicenses／RestoreLicenses 為非同步：建立遞送執行緒（internal-wm-backup-delivery Run）依序呼叫
// IWMStatusCallback::OnStatus 的 WMT_BACKUPRESTORE_BEGIN 與 WMT_BACKUPRESTORE_END（hr 為結果）。本引擎沒有 Windows Media DRM
// 授權儲存區（受保護的內容由讀取器回 NS_E_PROTECTED_CONTENT），可備份或還原的授權一律為零筆：作業只核對路徑存在且為目錄，
// 不寫入也不讀取備份檔，因此 WM_BACKUP_OVERWRITE 不會遇到既有備份（NS_E_DRM_BACKUP_EXISTS），WM_RESTORE_INDIVIDUALIZE 不需要
// 個別化（不送 WMT_BACKUPRESTORE_CONNECTING／DISCONNECTING）。WMCreateBackupRestorer 的 pCallback 不保留：狀態只送給每次作業
// 指定的回呼。
    if(family=="internal-wm-license-backup" || family=="internal-wm-license-restore" || family=="internal-wm-backup-props"){
        const auto offset=family=="internal-wm-license-backup"?0U:family=="internal-wm-license-restore"?unit:2U*unit;
        const bool operation=name=="BackupLicenses" || name=="RestoreLicenses";
        // 作業協程完成後的重入：先取走自己的續行再查物件（物件可能已在作業期間被最終 Release）。
        if(operation && service_callback::completed(this,threads_.current,service.symbol,state))
            return nested_continuation(state,memory,service.symbol,[](GuestState&,GuestMemory&)->service_callback::Task<std::optional<std::uint32_t>>{throw HostCallFault("服務續行重播不應重新建立");});
        const auto base=arg(0)-offset;const auto found=s.backups.find(base);
        if(found==s.backups.end())return done(name=="AddRef" || name=="Release"?0U:e_unexpected);
        const auto holder=found->second;auto& b=*holder;
        if(name=="QueryInterface")return done(query({{{iid_unknown,iid_license_backup},base},{{iid_license_restore},base+unit},{{iid_backup_restore_props},base+2*unit}},b.references));
        if(name=="AddRef")return done(++b.references);
        if(name=="Release"){
            if(--b.references)return done(b.references);
            b.released=true;s.backups.erase(found);(void)free_heap(memory,base,state);return done(0); // 進行中的作業持有狀態，照常送完通知
        }
        const auto find_prop=[&](std::u16string_view key){
            const auto folded=lower(key);
            return std::find_if(b.props.begin(),b.props.end(),[&](const std::pair<std::u16string,std::u16string>& p){return lower(p.first)==folded;});};
        if(family=="internal-wm-backup-props"){
            const auto read_name=[&](std::uint64_t pointer)->std::optional<std::u16string>{
                if(!pointer)return std::nullopt;auto key=read_text(pointer,1025);if(key.empty() || key.size()>1024)return std::nullopt;return key;};
            // 字串值的兩段式輸出：pValue 為 NULL 時只回長度；長度含結尾 0（WORD）。
            const auto value_out=[&](const std::u16string& value,std::uint64_t type_out,std::uint64_t buffer,std::uint64_t count)->std::uint32_t{
                const auto bytes=wm::header_detail::string_value(value);if(bytes.size()>0xffff)return e_unexpected;
                store32(type_out,static_cast<std::uint32_t>(wm::AttrType::String));
                if(buffer && load16(count)<bytes.size()){store16(count,bytes.size());return ns_sdk_buffer_too_small;}
                if(buffer)memory.write(GuestAddress{buffer},bytes);store16(count,bytes.size());return 0;};
            if(name=="GetPropCount"){if(!arg(1))return done(e_pointer);store16(arg(1),b.props.size());return done(0);}
            if(name=="GetPropByIndex"){
                // (wIndex, pwszName, pcchNameLen, pType, pValue, pcbLength)
                if(!arg(3) || !arg(4) || !arg(6))return done(e_pointer);if(u16(1)>=b.props.size())return done(e_invalidarg);
                const auto& prop=b.props[u16(1)];if(prop.first.size()+1>0xffff)return done(e_unexpected);
                const auto bytes=wm::header_detail::string_value(prop.second);if(bytes.size()>0xffff)return done(e_unexpected);
                const bool name_fits=!arg(2) || load16(arg(3))>=prop.first.size()+1,value_fits=!arg(5) || load16(arg(6))>=bytes.size();
                store32(arg(4),static_cast<std::uint32_t>(wm::AttrType::String));
                if(!name_fits || !value_fits){store16(arg(3),prop.first.size()+1);store16(arg(6),bytes.size());return done(ns_sdk_buffer_too_small);}
                if(arg(2))write_text(arg(2),prop.first);if(arg(5))memory.write(GuestAddress{arg(5)},bytes);
                store16(arg(3),prop.first.size()+1);store16(arg(6),bytes.size());return done(0);
            }
            if(name=="GetPropByName"){
                // (pszName, pType, pValue, pcbLength)
                if(!arg(2) || !arg(4))return done(e_pointer);const auto key=read_name(arg(1));if(!key)return done(e_invalidarg);
                const auto prop=find_prop(*key);if(prop==b.props.end())return done(asf_not_found);
                return done(value_out(prop->second,arg(2),arg(3),arg(4)));
            }
            if(name=="SetProp"){
                // (pszName, Type, pValue, WORD cbLength)：只接受 WMT_TYPE_STRING；值取到第一個 0 為止，同名屬性取代原值。
                const auto key=read_name(arg(1));if(!key || u32(2)!=static_cast<std::uint32_t>(wm::AttrType::String) || (u16(4)&1U))return done(e_invalidarg);
                if(u16(4) && !arg(3))return done(e_pointer);
                std::vector<std::uint8_t> bytes(u16(4));if(!bytes.empty())memory.read(GuestAddress{arg(3)},bytes);
                auto value=wm::header_detail::text(bytes,0,bytes.size());
                if(const auto prop=find_prop(*key);prop!=b.props.end())prop->second=std::move(value);
                else{if(b.props.size()>=0xffff)return done(e_invalidarg);b.props.emplace_back(*key,std::move(value));}
                return done(0);
            }
            if(name=="RemoveProp"){
                const auto key=read_name(arg(1));if(!key)return done(e_invalidarg);
                const auto prop=find_prop(*key);if(prop==b.props.end())return done(asf_not_found);b.props.erase(prop);return done(0);
            }
            if(name=="RemoveAllProps"){b.props.clear();return done(0);}
            return done(e_notimpl);
        }
        const bool restore=family=="internal-wm-license-restore";
        if(name=="CancelLicenseBackup" || name=="CancelLicenseRestore"){
            // 進行中的同類作業改以 E_ABORT 結束（WMT_BACKUPRESTORE_END 的 hr）；沒有作業時不做事。
            if(b.busy && b.restore==restore)b.cancel=true;
            return done(0);
        }
        if(!operation || (name=="RestoreLicenses")!=restore)return done(e_notimpl);
        // (dwFlags, pCallback)：WM_BACKUP_OVERWRITE（1）／WM_RESTORE_INDIVIDUALIZE（2）。同一物件同時只進行一個作業。
        if(!arg(2))return done(e_invalidarg);
        if(u32(1)&~(restore?2U:1U))return done(e_invalidarg);
        if(find_prop(restore?u"RestorePath":u"BackupPath")==b.props.end())return done(e_invalidarg);
        if(b.busy)return done(ns_drm_backuprestore_busy); // NS_E_DRM_BACKUPRESTORE_BUSY
        return nested_continuation(state,memory,service.symbol,[this,service,holder,restore](GuestState& gs,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(gs,m,service);const auto callback=call(2);
            const unsigned width=x86_?4U:8U;const auto pointer_bits=static_cast<std::uint8_t>(width*8);
            const auto method=[&m,width,pointer_bits](std::uint64_t object,unsigned slot){return m.load(GuestAddress{m.load(GuestAddress{object},pointer_bits)+slot*width},pointer_bits);};
            const auto entry=[this](std::string_view dll,std::string_view target){const auto stub=host_service_stub(dll,target);return stub.value?stub.value:resolve(dll,target).value;};
            const auto handle_of=[this](std::uint64_t value){return x86_?value&UINT32_MAX:value;};
            // 協程在第一個 co_await 之前同步執行（busy 的互斥不會中斷）；遞送執行緒沒有接手（建立失敗、取消）時由解構子清除 busy 與啟動代號。
            holder->busy=true;holder->cancel=false;holder->restore=restore;++holder->generation;
            struct Starting {WindowsServices& self;WmvcoreState::Backup& backup;std::uint64_t token{};bool active{true};
                ~Starting(){if(token)self.wmvcore_->backup_jobs.erase(token);if(active)backup.busy=false;}} guard{*this,*holder};
            (void)co_await service_callback::call(method(callback,1),{callback}); // 持有回呼的參考，遞送執行緒結束時歸還
            const auto token=wmvcore_->next_token++;
            wmvcore_->backup_jobs.emplace(token,WmvcoreState::BackupJob{holder,callback,restore});guard.token=token;
            const auto thread=handle_of(co_await service_callback::call_value(entry("kernel32.dll","CreateThread"),{0,0,resolve("internal-wm-backup-delivery","Run").value,token,0,0}));
            guard.token=0;
            if(!thread){
                wmvcore_->backup_jobs.erase(token);
                (void)co_await service_callback::call(method(callback,2),{callback});
                call.return_to(gs,e_outofmemory);co_return std::nullopt;
            }
            guard.active=false; // busy 改由遞送執行緒清除
            (void)co_await service_callback::call(entry("kernel32.dll","CloseHandle"),{thread});
            call.return_to(gs,0);co_return std::nullopt;
        });
    }

    if(family=="internal-wm-backup-delivery" && name=="Run"){
        // 備份還原的遞送執行緒（CreateThread 的進入點，參數為啟動代號）：OnStatus(WMT_BACKUPRESTORE_BEGIN) → 作業 → OnStatus(WMT_BACKUPRESTORE_END)
        // → 歸還回呼的參考，執行緒結束碼為 0。
        std::optional<WmvcoreState::BackupJob> job;
        if(!service_callback::completed(this,threads_.current,service.symbol,state)){
            const auto found=s.backup_jobs.find(arg(0));if(found==s.backup_jobs.end())return done(0);
            job=std::move(found->second);s.backup_jobs.erase(found);
        }
        return nested_continuation(state,memory,service.symbol,[this,service,job](GuestState& gs,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(gs,m,service);
            if(!job){call.return_to(gs,0);co_return std::nullopt;}
            auto& b=*job->backup;const auto callback=job->callback;
            // 送出 WMT_BACKUPRESTORE_END 前清除 busy（作業已完成，END 回呼中或收到通知的其他執行緒可以立即開始下一個作業）；取消（執行緒在
            // 回呼中結束、TerminateThread）時由解構子清除。世代不同表示已有新作業開始，不清除它的狀態。
            struct Busy {WmvcoreState::Backup& backup;std::uint64_t generation;~Busy(){if(backup.generation==generation){backup.busy=false;backup.cancel=false;}}} busy{b,b.generation};
            const unsigned width=x86_?4U:8U;const auto pointer_bits=static_cast<std::uint8_t>(width*8);
            const auto method=[&m,width,pointer_bits](std::uint64_t object,unsigned slot){return m.load(GuestAddress{m.load(GuestAddress{object},pointer_bits)+slot*width},pointer_bits);};
            // IWMStatusCallback::OnStatus(Status, hr, dwType, pValue, pvContext)：pValue 為 NULL、dwType 為 WMT_TYPE_DWORD。
            (void)co_await service_callback::call(method(callback,3),{callback,21,0,0,0,0}); // WMT_BACKUPRESTORE_BEGIN
            std::uint32_t hr=0;
            if(b.cancel)hr=e_abort;
            else{
                const auto key=lower(job->restore?u"RestorePath":u"BackupPath");
                const auto prop=std::find_if(b.props.begin(),b.props.end(),[&](const std::pair<std::u16string,std::u16string>& p){return lower(p.first)==key;});
                const auto path=prop!=b.props.end() && !prop->second.empty()?host_path(prop->second):std::nullopt;
                if(!path)hr=e_invalidarg;
                else if(const auto info=filesystem_.information(*path);info.error)hr=0x80070000U|(info.error&0xffffU);
                else if(!(info.metadata.attributes&0x10U))hr=0x8007010bU; // HRESULT_FROM_WIN32(ERROR_DIRECTORY)
                // 沒有授權儲存區：可備份／還原的授權為零筆，路徑有效即完成。
            }
            if(!hr && b.cancel)hr=e_abort;
            b.busy=false;b.cancel=false;
            (void)co_await service_callback::call(method(callback,3),{callback,27,hr,0,0,0}); // WMT_BACKUPRESTORE_END
            (void)co_await service_callback::call(method(callback,2),{callback});
            call.return_to(gs,0);co_return std::nullopt;
        });
    }
