// rstrtmgr.dll（Restart Manager）：安裝程式用來找出占用檔案的程序、關閉並重新啟動它們。回傳值是 Win32 錯誤碼。
// 工作階段記錄登記的檔案、程序（RM_UNIQUE_PROCESS｛pid, FILETIME 啟動時間｝）與服務，以及篩選條件。
// 受影響清單：登記的程序中仍在執行者；登記的檔案若是某個執行中登記程序的映像也算。本程序以外的檔案占用關係沒有來源可查
// （沙盒內各程序的開啟檔案表不互通），因此只登記檔案時清單為空。沙盒沒有服務控制管理員管理的服務。
// RM_PROCESS_INFO（668 位元組）：+0 pid、+4 啟動時間、+12 strAppName[256]、+524 strServiceShortName[64]、+652 ApplicationType、
// +656 AppStatus、+660 TSSessionId、+664 bRestartable。
if(service.family=="rstrtmgr.dll"){
    struct RestartSession {std::u16string key;std::vector<std::u16string> files,services;std::vector<std::pair<std::uint32_t,std::uint64_t>> processes;
        // 篩選：{模組, pid, 服務, 動作, 啟動時間, 觸發條件（RmFilterTriggerFile 1、Process 2、Service 3，依 RmAddFilter 實際給的對象）}
        std::vector<std::tuple<std::u16string,std::uint32_t,std::u16string,std::uint32_t,std::uint64_t,std::uint32_t>> filters;std::vector<std::uint32_t> stopped;};
    struct RestartSessions {std::mutex lock;std::map<std::uint32_t,RestartSession> items;std::uint32_t next{1};};
    static RestartSessions sessions;
    const WindowsCall call(state,memory,service);const auto name=service.symbol;
    const auto done=[&](std::uint64_t value){call.return_to(state,value);return std::optional<std::uint32_t>{};};
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const std::lock_guard guard(sessions.lock);
    try{
        if(name=="RmStartSession"){
            // (DWORD* pSessionHandle, DWORD dwSessionFlags, WCHAR strSessionKey[33])：金鑰是 32 個十六進位字元。
            if(!call(0) || !call(2) || static_cast<std::uint32_t>(call(1)))return done(87);
            if(sessions.items.size()>=64)return done(353); // ERROR_MAX_SESSIONS_REACHED
            memory.check(GuestAddress{call(0)},4,Access::Write);memory.check(GuestAddress{call(2)},66,Access::Write);
            const auto handle=sessions.next++;RestartSession session;
            constexpr char16_t digits[]=u"0123456789abcdef";
            const auto seed=(runtime_.host_clock?detail::monotonic_ticks():runtime_.clock_ticks)^(std::uint64_t{process_id()}<<32)^(std::uint64_t{handle}*0x9e3779b97f4a7c15ULL);
            auto value=seed;for(unsigned i=0;i<32;++i){value=value*6364136223846793005ULL+1442695040888963407ULL;session.key+=digits[(value>>59)&15U];}
            memory.write(GuestAddress{call(2)},utf16_bytes(session.key));memory.store(GuestAddress{call(0)},32,handle);
            sessions.items.emplace(handle,std::move(session));return done(0);
        }
        if(name=="RmJoinSession"){
            // (DWORD* pSessionHandle, const WCHAR strSessionKey[])：加入既有工作階段（次要安裝程式）。
            if(!call(0) || !call(1))return done(87);const auto key=read_utf16(memory,GuestAddress{call(1)},33);
            for(const auto& [handle,session]:sessions.items)if(session.key==key){memory.store(GuestAddress{call(0)},32,handle);return done(0);}
            return done(87);
        }
        const auto found=sessions.items.find(static_cast<std::uint32_t>(call(0)));
        if(found==sessions.items.end())return done(6);
        auto& session=found->second;
        if(name=="RmEndSession"){sessions.items.erase(found);return done(0);}
        if(name=="RmRegisterResources"){
            // (h, nFiles, LPCWSTR rgsFileNames[], nApplications, RM_UNIQUE_PROCESS rgApplications[], nServices, LPCWSTR rgsServiceNames[])
            const auto files=static_cast<std::uint32_t>(call(1)),apps=static_cast<std::uint32_t>(call(3)),services=static_cast<std::uint32_t>(call(5));
            if((files && !call(2)) || (apps && !call(4)) || (services && !call(6)) || files>65536 || apps>65536 || services>65536)return done(87);
            auto next=session;
            for(std::uint32_t i=0;i<files;++i){const auto at=memory.load(GuestAddress{call(2)+i*unit},bits);if(!at)return done(87);next.files.push_back(read_utf16(memory,GuestAddress{at},32768));}
            for(std::uint32_t i=0;i<apps;++i)next.processes.emplace_back(static_cast<std::uint32_t>(memory.load(GuestAddress{call(4)+i*12},32)),memory.load(GuestAddress{call(4)+i*12+4},64));
            for(std::uint32_t i=0;i<services;++i){const auto at=memory.load(GuestAddress{call(6)+i*unit},bits);if(!at)return done(87);next.services.push_back(read_utf16(memory,GuestAddress{at},256));}
            session=std::move(next);return done(0);
        }
        if(name=="RmAddFilter" || name=="RmRemoveFilter"){
            // (h, strModuleName, RM_UNIQUE_PROCESS* pProcess, strServiceShortName[, RM_FILTER_ACTION])：三個對象恰好指定一個；動作 RmNoRestart 1、RmNoShutdown 2。
            const unsigned given=(call(1)?1U:0U)+(call(2)?1U:0U)+(call(3)?1U:0U);if(given!=1)return done(87);
            const auto module=call(1)?read_utf16(memory,GuestAddress{call(1)},32768):std::u16string{};
            const auto pid=call(2)?static_cast<std::uint32_t>(memory.load(GuestAddress{call(2)},32)):0U;const auto started=call(2)?memory.load(GuestAddress{call(2)+4},64):0U;
            const auto short_name=call(3)?read_utf16(memory,GuestAddress{call(3)},256):std::u16string{};
            const std::uint32_t trigger=call(1)?1U:call(2)?2U:3U;
            const auto same=[&](const auto& item){return std::get<5>(item)==trigger && (trigger==1?std::get<0>(item)==module:trigger==2?std::get<1>(item)==pid && std::get<4>(item)==started:std::get<2>(item)==short_name);};
            if(name=="RmRemoveFilter"){const auto removed=std::erase_if(session.filters,same);return done(removed?0U:1168U);} // ERROR_NOT_FOUND
            const auto action=static_cast<std::uint32_t>(call(4));if(action!=1 && action!=2)return done(87);
            std::erase_if(session.filters,same);session.filters.emplace_back(module,pid,short_name,action,started,trigger);return done(0);
        }
        // RmCancelCurrentTask(h)：工作階段的作業都在呼叫端同步完成並持有工作階段鎖，取得鎖時已沒有進行中的作業。
        if(name=="RmCancelCurrentTask")return done(0);
        if(name=="RmGetFilterList"){
            // (h, PBYTE pbFilterBuf, DWORD cbFilterBuf, LPDWORD cbFilterBufNeeded)：依序輸出 RM_FILTER_INFO｛FilterAction, FilterTrigger, cbNextOffset,
            // union｛LPWSTR strFilename; RM_UNIQUE_PROCESS Process; LPWSTR strServiceShortName｝｝（x86 24／x64 32 位元組），字串接在各自的紀錄之後；
            // cbNextOffset 是到下一筆的相對位移，最後一筆為 0。觸發條件 RmFilterTriggerFile 1、Process 2、Service 3。
            if(!call(3))return done(87);
            const std::uint64_t record=x86_?24U:32U,union_at=x86_?12U:16U;
            std::vector<std::uint64_t> offsets;std::uint64_t total=0;
            // 檔案與服務篩選的字串（含結尾 0，空字串也輸出）接在紀錄之後並對齊 8 位元組；程序篩選只有 RM_UNIQUE_PROCESS。
            for(const auto& item:session.filters){offsets.push_back(total);total+=record;
                if(std::get<5>(item)!=2)total=(total+((std::get<5>(item)==1?std::get<0>(item):std::get<2>(item)).size()+1)*2+7)&~std::uint64_t{7};}
            if(total>0xffffffffULL)return done(8);
            memory.store(GuestAddress{call(3)},32,total);
            if(static_cast<std::uint32_t>(call(2))<total || (total && !call(1)))return done(122); // ERROR_INSUFFICIENT_BUFFER
            std::vector<std::uint8_t> bytes(static_cast<std::size_t>(total));
            const auto put=[&](std::uint64_t at,std::uint64_t value,unsigned size){for(unsigned i=0;i<size;++i)bytes[static_cast<std::size_t>(at+i)]=static_cast<std::uint8_t>(value>>(8*i));};
            for(std::size_t i=0;i<session.filters.size();++i){
                const auto& [module,pid,short_name,action,started,trigger]=session.filters[i];const auto at=offsets[i];
                put(at,action,4);put(at+4,trigger,4);put(at+8,i+1<offsets.size()?offsets[i+1]-at:0,4);
                if(trigger==2){put(at+union_at,pid,4);put(at+union_at+4,started,8);continue;}
                const auto& text=trigger==1?module:short_name;put(at+union_at,call(1)+at+record,unit);
                for(std::size_t c=0;c<text.size();++c)put(at+record+c*2,text[c],2);
            }
            if(!bytes.empty())memory.write(GuestAddress{call(1)},bytes);
            return done(0);
        }
        // 查詢登記程序的現況：仍在執行且啟動時間相符者。
        struct Live {std::uint32_t pid{};std::uint64_t started{};std::u16string image;std::uint32_t terminal{};};
        const auto probe=[&](std::uint32_t pid,std::uint64_t expected)->std::optional<Live>{
            const auto handle=nested_service(state,memory,"kernel32.dll","OpenProcess",{0x1000,0,pid});if(!handle)return {};
            Live live;live.pid=pid;const auto scratch=allocate_heap(memory,32+8+2*1024);
            if(scratch){
                if(nested_service(state,memory,"kernel32.dll","GetProcessTimes",{handle,scratch,scratch+8,scratch+16,scratch+24}))live.started=memory.load(GuestAddress{scratch},64);
                memory.store(GuestAddress{scratch+32},32,1024);
                if(nested_service(state,memory,"kernel32.dll","QueryFullProcessImageNameW",{handle,0,scratch+40,scratch+32}))live.image=read_utf16(memory,GuestAddress{scratch+40},1024);
                if(nested_service(state,memory,"kernel32.dll","ProcessIdToSessionId",{pid,scratch+32}))live.terminal=static_cast<std::uint32_t>(memory.load(GuestAddress{scratch+32},32));
                (void)free_heap(memory,scratch,state);
            }
            (void)nested_service(state,memory,"kernel32.dll","CloseHandle",{handle});
            if(expected && live.started && live.started!=expected)return {}; // pid 已被另一個程序重用
            return live;};
        const auto affected=[&]{std::vector<Live> list;for(const auto& [pid,started]:session.processes){
                if(std::any_of(list.begin(),list.end(),[&](const auto& item){return item.pid==pid;}))continue;
                if(std::find(session.stopped.begin(),session.stopped.end(),pid)!=session.stopped.end())continue;
                if(auto live=probe(pid,started))list.push_back(std::move(*live));}return list;};
        const auto lowered=[](std::u16string value){for(auto& c:value)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c-u'A'+u'a');return value;};
        const auto filtered=[&](const Live& live,std::uint32_t action){return std::any_of(session.filters.begin(),session.filters.end(),[&](const auto& item){
            return std::get<3>(item)==action && ((std::get<5>(item)==2 && std::get<1>(item)==live.pid) || (std::get<5>(item)==1 && !std::get<0>(item).empty() && lowered(std::get<0>(item))==lowered(live.image)));});};
        if(name=="RmGetList"){
            // (h, UINT* pnProcInfoNeeded, UINT* pnProcInfo, RM_PROCESS_INFO rgAffectedApps[], DWORD* lpdwRebootReasons)
            if(!call(1) || !call(2) || !call(4))return done(87);
            const auto capacity=static_cast<std::uint32_t>(memory.load(GuestAddress{call(2)},32));if(capacity && !call(3))return done(87);
            const auto list=affected();
            memory.store(GuestAddress{call(1)},32,list.size());memory.store(GuestAddress{call(4)},32,0); // RmRebootReasonNone
            if(capacity<list.size())return done(234); // ERROR_MORE_DATA
            constexpr std::size_t record=668;std::vector<std::uint8_t> bytes(list.size()*record);
            const auto put=[&](std::size_t at,std::uint64_t value,unsigned size){for(unsigned i=0;i<size;++i)bytes[at+i]=static_cast<std::uint8_t>(value>>(8*i));};
            for(std::size_t i=0;i<list.size();++i){const auto base=i*record;const auto& live=list[i];
                put(base,live.pid,4);put(base+4,live.started,8);
                auto title=live.image;if(const auto slash=title.find_last_of(u"\\/");slash!=title.npos)title.erase(0,slash+1);title.resize(std::min<std::size_t>(title.size(),255));
                for(std::size_t c=0;c<title.size();++c)put(base+12+c*2,title[c],2);
                put(base+652,0,4);          // RmUnknownApp：無法從外部判定是否有主視窗
                put(base+656,1,4);          // RmStatusRunning
                put(base+660,live.terminal,4);put(base+664,0,4); // 未以 RegisterApplicationRestart 登記重新啟動命令
            }
            if(!bytes.empty())memory.write(GuestAddress{call(3)},bytes);
            memory.store(GuestAddress{call(2)},32,list.size());return done(0);
        }
        if(name=="RmShutdown"){
            // (h, ULONG lActionFlags, RM_WRITE_STATUS_CALLBACK)：RmForceShutdown 1、RmShutdownOnlyRegistered 0x10。
            // 沒有可協調的關閉通道（登記程序不保證有訊息迴圈），只有指定強制關閉時才終止程序；否則仍在執行就回 ERROR_FAIL_SHUTDOWN。
            const auto flags=static_cast<std::uint32_t>(call(1));if(flags&~0x11U)return done(87);
            bool failed=false;
            for(const auto& live:affected()){
                if(filtered(live,2))continue;
                if(!(flags&1U)){failed=true;continue;}
                const auto handle=nested_service(state,memory,"kernel32.dll","OpenProcess",{0x1,0,live.pid});if(!handle){failed=true;continue;}
                if(nested_service(state,memory,"kernel32.dll","TerminateProcess",{handle,0}))session.stopped.push_back(live.pid);else failed=true;
                (void)nested_service(state,memory,"kernel32.dll","CloseHandle",{handle});
            }
            return done(failed?351U:0U);
        }
        if(name=="RmRestart"){
            // (h, DWORD dwRestartFlags（保留，須為 0）, RM_WRITE_STATUS_CALLBACK)：重新啟動 RmShutdown 關閉的程序。
            // 被關閉的程序沒有登記重新啟動命令列，無法重新啟動：ERROR_FAIL_RESTART。
            if(static_cast<std::uint32_t>(call(1)))return done(87);
            return done(session.stopped.empty()?0U:352U);
        }
        throw HostCallFault("未知的 Restart Manager 入口");
    }catch(const MemoryFault&){return done(998);}catch(const std::bad_alloc&){return done(8);}
}
