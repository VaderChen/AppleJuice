// 非同步複合文件（URL moniker 下載使用的 IFillLockBytes 包裝物件）。
// 包裝物件在客體堆積上是兩個 vtable 指標：+0 為 IFillLockBytes、+unit 為 ILockBytes，兩個介面共用參照計數，並持有底層 ILockBytes 的一個參照。
// FillAppend 依序寫到已填入範圍的尾端（起點為建立時底層的大小）；FillAt 依官方文件，系統實作不支援，回 E_NOTIMPL。
// 透過 ILockBytes 讀取尚未填入的範圍：Terminate 之前回 E_PENDING，SetFillSize 之後超出宣告大小回 E_FAIL；
// Terminate(FALSE) 之後回到底層的一般讀取（檔尾讀取不足不算錯誤），Terminate(TRUE) 之後未填入的範圍回 STG_E_INCOMPLETE；
// Terminate 之後再 FillAppend／SetFillSize 回 STG_E_TERMINATED。其餘 ILockBytes 方法改寫 this 後直接轉到底層同一方法。
// StgOpenAsyncDocfileOnIFillLockBytes 沿用 StgOpenStorageOnILockBytes 的開啟流程（不支援 STGM_PRIORITY）。本專案的複合文件在開啟時
// 讀入整份資料，開啟後不再存取未下載的範圍，因此資料尚未完整（未 Terminate 且未以 SetFillSize 宣告並填滿）時回 E_PENDING 讓呼叫者稍後重試；
// 回傳的根儲存不提供 IProgressNotify 連接點（開啟成功時資料已完整，不會再有等待中的讀取需要通知）。
// 所有會改變狀態的步驟都放在協程內：續行完成後原 API 會從進入點重新進入一次取回結果，進入協程前不可有副作用。
if(service.family=="internal-storage-fill" || service.family=="internal-storage-fill-bytes" || service.symbol=="StgGetIFillLockBytesOnFile" ||
   service.symbol=="StgGetIFillLockBytesOnILockBytes" || service.symbol=="StgOpenAsyncDocfileOnIFillLockBytes"){
    constexpr std::uint32_t pending=0x8000000aU,fail=0x80004005U,invalid_argument=0x80070057U,not_implemented=0x80004001U,unexpected=0x8000ffffU;
    constexpr std::uint32_t out_of_memory=0x8007000eU,no_interface=0x80004002U,null_pointer=0x80004003U,incomplete=0x80030201U,stopped=0x80030202U;
    const auto fill_name=service.symbol;const unsigned fill_unit=x86_?4:8;const auto fill_bits=static_cast<std::uint8_t>(fill_unit*8);
    // 檔案系統錯誤沿用 StgOpenStorage 的對應：找不到、路徑、拒絕存取、共用／鎖定衝突與已存在改為 STG_E_*。
    const auto file_status=[](std::uint32_t status){const auto code=status&0xffffU;
        if((status&0xffff0000U)==0x80070000U && (code==2 || code==3 || code==5 || code==32 || code==33 || code==80))return 0x80030000U|code;return status;};
    // 客體 ILockBytes 方法的引數：Win32 的 ULARGE_INTEGER 以兩個 32 位元堆疊槽傳遞，Win64 以一個 64 位元暫存器／槽傳遞。
    const auto lock_bytes_arguments=[this](std::uint64_t object,std::uint64_t offset,std::initializer_list<std::uint64_t> rest){
        std::vector<std::uint64_t> values{object};if(x86_){values.push_back(offset&UINT32_MAX);values.push_back(offset>>32);}else values.push_back(offset);
        values.insert(values.end(),rest.begin(),rest.end());return values;};
    // 協程期間避免同一包裝物件重疊填入；結束（含例外）時清除，物件已釋放則略過。
    struct Appending {
        WindowsServices& services;std::uint64_t base;bool active{};
        ~Appending(){if(!active)return;try{auto& fills=services.storage_bridge().fills;const auto found=fills.find(base);if(found!=fills.end())found->second.appending=false;}catch(...){}}
    };
    if(fill_name=="StgGetIFillLockBytesOnFile" || fill_name=="StgGetIFillLockBytesOnILockBytes"){
        return nested_continuation(state,memory,fill_name,[this,service,file_status](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);const unsigned unit=x86_?4:8;const auto bits=static_cast<std::uint8_t>(unit*8);
            const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
            const bool file=service.symbol=="StgGetIFillLockBytesOnFile";
            std::uint64_t backend=file?0:call(0),add_ref=0,release=0,query=0;std::uint32_t status=0;bool held=false;
            try{
                if(!call(1))status=invalid_argument;
                else{m.store(GuestAddress{call(1)},bits,0);
                    if(!call(0))status=invalid_argument;
                    else if(file){
                        // 檔名指向 moniker 先建立的暫存檔；不存在時建立新檔。以讀寫、拒絕他人寫入開啟，不截斷既有內容。
                        const auto path=normalized_windows_path(read_utf16(m,GuestAddress{call(0)},32767),runtime_.current_directory);
                        status=open_file_object(m,path,0x22U,0,false,true,backend);
                        if(status==0x80070002U)status=open_file_object(m,path,0x22U,0,true,true,backend);
                        status=file_status(status);held=!status;
                    }
                    if(!status){
                        const auto entry_point=[&](unsigned slot){const auto target=storage::method(m,backend,slot);if(!handles(GuestAddress{target}))m.check(GuestAddress{target},1,Access::Execute);return target;};
                        // 先取 Release：後續槽位失敗時，已開啟的檔案物件仍能釋放。
                        release=entry_point(2);add_ref=entry_point(1);query=entry_point(9);
                    }
                }
            }catch(const storage::Error& error){status=error.status;} // vtable 或槽位為 0（storage::method）
            catch(const MemoryFault&){status=storage::pointer_error;}catch(const std::invalid_argument&){status=storage::invalid_name;}catch(const std::bad_alloc&){status=out_of_memory;}
            if(status && held && release){(void)co_await service_callback::call(release,{backend});}
            if(status)co_return finish(status);
            // 已填入範圍從底層目前的大小開始（FillAppend 附加到既有位元組陣列的尾端）。
            GuestScratch scratch(*this,m,s);const auto statstg=scratch.allocate(96);std::uint64_t size=0;
            if(!statstg)status=out_of_memory;
            else{m.write(GuestAddress{statstg},std::array<std::uint8_t,96>{});
                status=co_await service_callback::call(query,{backend,statstg,1});
                if(!(status&0x80000000U)){size=m.load(GuestAddress{statstg+(x86_?8U:16U)},64);status=0;}}
            if(!status && !held){(void)co_await service_callback::call(add_ref,{backend});held=true;}
            std::uint64_t base=0;
            if(!status){
                try{
                    auto& bridge=storage_bridge();
                    if(bridge.fills.size()<65536){
                        constexpr std::array<std::string_view,2> families{"internal-storage-fill","internal-storage-fill-bytes"};
                        for(unsigned i=0;i<2;++i){auto& table=bridge.fill_tables[i];if(table)continue;std::vector<WindowsServiceDescriptor> methods;
                            for(const auto& entry:storage_service_descriptors())if(entry.family==families[i])methods.push_back(entry);
                            const auto address=runtime_allocate(m,{},methods.size()*unit);
                            for(std::size_t k=0;k<methods.size();++k)m.store(GuestAddress{address+k*unit},bits,resolve(methods[k].family,methods[k].symbol).value);table=address;}
                        base=allocate_heap(m,2*unit);
                        if(base){
                            try{m.store(GuestAddress{base},bits,bridge.fill_tables[0]);m.store(GuestAddress{base+unit},bits,bridge.fill_tables[1]);
                                StorageState::FillBytes entry;entry.backend=backend;entry.filled=size;bridge.fills.emplace(base,entry);}
                            catch(...){(void)free_heap(m,base,s);base=0;throw;}
                        }
                    }
                }catch(const std::bad_alloc&){base=0;}catch(const MemoryFault&){base=0;}
                if(!base)status=out_of_memory;
            }
            if(status && held){(void)co_await service_callback::call(release,{backend});}
            if(status)co_return finish(status);
            try{m.store(GuestAddress{call(1)},bits,base);}catch(const MemoryFault&){status=storage::pointer_error;}
            if(status){
                // 呼叫者的輸出位置在協程期間失效：撤回包裝物件並釋放底層參照。
                auto& fills=storage_bridge().fills;fills.erase(base);(void)free_heap(m,base,s);
                (void)co_await service_callback::call(release,{backend});co_return finish(status);
            }
            co_return finish(0);
        });
    }
    const WindowsCall fill_arg(state,memory,service);
    const auto fill_done=[&](std::uint64_t result){fill_arg.return_to(state,result);return std::optional<std::uint32_t>{};};
    try{
        auto& bridge=storage_bridge();
        if(fill_name=="StgOpenAsyncDocfileOnIFillLockBytes"){
            const auto output=fill_arg(3);if(!output)return fill_done(storage::pointer_error);memory.store(GuestAddress{output},fill_bits,0);
            if(!fill_arg(0))return fill_done(storage::pointer_error);
            const auto mode=static_cast<std::uint32_t>(fill_arg(1)),flags=static_cast<std::uint32_t>(fill_arg(2));
            if(flags&~1U)return fill_done(invalid_argument); // ASYNC_MODE_COMPATIBILITY(1)／ASYNC_MODE_DEFAULT(0)
            if(mode&0x40000U)return fill_done(storage::invalid_flag); // 不支援 STGM_PRIORITY
            storage::mode(mode,true,false,false);
            const auto found=bridge.fills.find(fill_arg(0));if(found==bridge.fills.end())return fill_done(invalid_argument);
            const auto& entry=found->second;const bool complete=entry.sized && entry.filled>=entry.limit;
            if(!entry.terminated && !complete)return fill_done(pending);
            if(entry.terminated && entry.canceled && !complete)return fill_done(incomplete);
            if(bridge.operations.size()>=4096)return fill_done(storage::no_memory);
            StorageState::Operation operation;operation.kind=StorageState::Kind::Open;operation.backend=found->first+fill_unit;operation.output=output;operation.mode=mode;
            const auto token=bridge.next_operation++;bridge.operations.emplace(token,std::move(operation));return resume_storage(state,memory,token,0);
        }
        const bool bytes=service.family=="internal-storage-fill-bytes";
        const auto base=bytes?fill_arg(0)-fill_unit:fill_arg(0);const auto found=bridge.fills.find(base);
        if(found==bridge.fills.end())return fill_done(storage::pointer_error);
        auto& entry=found->second;
        // 改寫 this 後跳到底層同一方法；返回位址與其餘引數不變，由底層直接返回原呼叫者。
        const auto forward=[&](unsigned slot){
            const auto target=storage::method(memory,entry.backend,slot);if(!handles(GuestAddress{target}))memory.check(GuestAddress{target},1,Access::Execute);
            if(x86_)memory.store(GuestAddress{state.reg(Gpr::Rsp)+4},32,entry.backend);else state.reg(Gpr::Rcx)=entry.backend;
            state.rip=GuestAddress{target};return std::optional<std::uint32_t>{};};
        if(fill_name=="QueryInterface"){
            if(!fill_arg(2))return fill_done(null_pointer);memory.store(GuestAddress{fill_arg(2)},fill_bits,0);if(!fill_arg(1))return fill_done(null_pointer);
            std::array<std::uint8_t,16> iid{};memory.read(GuestAddress{fill_arg(1)},iid);
            constexpr std::array<std::uint8_t,16> unknown{0,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46},lock_bytes{0x0a,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
            constexpr std::array<std::uint8_t,16> fill_lock_bytes{0x10,0xf0,0xca,0x99,0x5e,0x41,0xcf,0x11,0x88,0x14,0x00,0xaa,0x00,0xb5,0x69,0xf5};
            if(iid!=unknown && iid!=lock_bytes && iid!=fill_lock_bytes)return fill_done(no_interface);
            ++entry.references;memory.store(GuestAddress{fill_arg(2)},fill_bits,iid==lock_bytes?base+fill_unit:base);return fill_done(0);
        }
        if(fill_name=="AddRef")return fill_done(++entry.references);
        if(fill_name=="Release"){
            const auto count=--entry.references;if(count)return fill_done(count);
            const auto backend=entry.backend;bridge.fills.erase(found);(void)free_heap(memory,base,state);
            std::vector<GuestCallback> callbacks;callbacks.push_back({storage::method(memory,backend,2),{backend}});
            start_callbacks(state,memory,std::move(callbacks),Continuation::Return,0);return std::nullopt;
        }
        if(fill_name=="FillAt")return fill_done(not_implemented); // 官方文件：系統提供的實作不支援 FillAt。
        if(fill_name=="SetFillSize"){
            if(entry.terminated)return fill_done(stopped);if(fill_arg(1)<entry.filled)return fill_done(invalid_argument);
            entry.sized=true;entry.limit=fill_arg(1);return fill_done(0);
        }
        if(fill_name=="Terminate"){
            // 第一次 Terminate 的結果為準；之後的呼叫不改變狀態。
            if(!entry.terminated){entry.terminated=true;entry.canceled=static_cast<std::uint32_t>(fill_arg(1))!=0;}return fill_done(0);
        }
        if(fill_name=="ReadAt"){
            const auto offset=fill_arg(1);const auto count=static_cast<std::uint32_t>(fill_arg(3));
            const auto end=offset>UINT64_MAX-count?UINT64_MAX:offset+count;
            if(count && end>entry.filled && !(entry.terminated && !entry.canceled)){
                if(fill_arg(4))memory.store(GuestAddress{fill_arg(4)},32,0);
                return fill_done(entry.terminated?incomplete:((entry.sized && end>entry.limit)?fail:pending));
            }
            return forward(3);
        }
        if(fill_name=="FillAppend" || fill_name=="WriteAt"){
            // FillAppend 寫在已填入範圍的尾端；ILockBytes::WriteAt（例如以讀寫模式開啟的儲存提交時）寫入的範圍同樣視為可讀資料。
            return nested_continuation(state,memory,fill_name,[this,service,lock_bytes_arguments](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                const WindowsCall call(s,m,service);const unsigned unit=x86_?4:8;
                const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
                const bool append=service.symbol=="FillAppend";
                const auto object=append?call(0):call(0)-unit,data=call(append?1:2),reported=call(append?3:4);
                const auto count=static_cast<std::uint32_t>(call(append?2:3));
                std::uint64_t backend=0,offset=0,target=0;std::uint32_t status=0;Appending guard{*this,object,false};
                try{
                    auto& fills=storage_bridge().fills;const auto found=fills.find(object);
                    if(found==fills.end())status=storage::pointer_error;
                    else{auto& entry=found->second;offset=append?entry.filled:call(1);
                        if(append && entry.terminated)status=stopped;
                        else if(entry.appending)status=unexpected;
                        else if(count && !data)status=append?invalid_argument:storage::pointer_error;
                        else if(count>UINT64_MAX-offset || (append && entry.sized && offset+count>entry.limit))status=invalid_argument;
                        else{
                            if(reported)m.store(GuestAddress{reported},32,0);
                            backend=entry.backend;target=storage::method(m,backend,4);if(!handles(GuestAddress{target}))m.check(GuestAddress{target},1,Access::Execute);
                            if(count){entry.appending=true;guard.active=true;}
                        }
                    }
                }catch(const MemoryFault&){status=storage::pointer_error;}catch(const std::bad_alloc&){status=out_of_memory;}
                if(status || !count)co_return finish(status);
                GuestScratch scratch(*this,m,s);const auto written=scratch.allocate(4);
                if(!written)co_return finish(out_of_memory);
                m.store(GuestAddress{written},32,0);
                status=co_await service_callback::call(target,lock_bytes_arguments(backend,offset,{data,count,written}));
                // 底層報告的位元組數即使在錯誤時也已寫入檔案，一併計入已填入範圍。
                const auto moved=std::min<std::uint32_t>(count,static_cast<std::uint32_t>(m.load(GuestAddress{written},32)));
                try{
                    auto& fills=storage_bridge().fills;const auto found=fills.find(object);
                    if(found!=fills.end()){auto& entry=found->second;entry.appending=false;guard.active=false;
                        entry.filled=std::max(entry.filled,offset+moved);if(!append && entry.sized)entry.limit=std::max(entry.limit,entry.filled);}
                    if(reported)m.store(GuestAddress{reported},32,moved);
                }catch(const MemoryFault&){if(!(status&0x80000000U))status=storage::pointer_error;}catch(const std::bad_alloc&){if(!(status&0x80000000U))status=out_of_memory;}
                co_return finish(status);
            });
        }
        constexpr std::array<std::string_view,10> slots{"QueryInterface","AddRef","Release","ReadAt","WriteAt","Flush","SetSize","LockRegion","UnlockRegion","Stat"};
        for(unsigned i=5;i<slots.size();++i)if(bytes && fill_name==slots[i])return forward(i);
        throw HostCallFault("未分類的 IFillLockBytes 方法");
    }catch(const storage::Error& error){return fill_done(error.status);}catch(const MemoryFault&){return fill_done(storage::pointer_error);}catch(const std::bad_alloc&){return fill_done(storage::no_memory);}
}
