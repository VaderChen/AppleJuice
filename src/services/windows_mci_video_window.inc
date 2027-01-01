        // 影片的預設顯示視窗（類別 AVIWnd32）：開啟有畫面的影片時建立，MCI_PLAY 才顯示；樣式與父視窗取自 MCI_DGV_OPEN_WS／
        // MCI_DGV_OPEN_PARENT，MCI_WINDOW 可改用應用程式的視窗或換回預設視窗，MCI_CLOSE 時銷毀。
        // 需要視窗訊息的步驟以巢狀回呼依序執行；步驟成功後才送出 MCI_NOTIFY 並傳回結果。
        const auto window_steps=[&](std::uint32_t device,auto steps){
            const auto target=callback;
            return nested_continuation(state,memory,"MCI 影片視窗",
                [this,service,steps,device,target](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                    const WindowsCall call(s,m,service);
                    GuestScratch scratch(*this,m,s);
                    const auto api=[this](std::string_view family,std::string_view symbol,std::vector<std::uint64_t> values)
                        ->service_callback::Task<std::uint64_t>{
                        co_return co_await service_callback::call_value(resolve(family,symbol).value,std::move(values));
                    };
                    std::uint32_t error=0;
                    try{error=co_await steps(api,m,scratch);}
                    catch(const mci::Error& failure){error=failure.code;}
                    catch(const MemoryFault&){error=mci::missing_parameter;}
                    catch(const std::bad_alloc&){error=mci::memory;}
                    if(!error && target)notify_mci(device,target,1);
                    // 裝置表在步驟之前就已更新，不可重新進入原命令。
                    call.return_to(s,error);
                    service_callback::return_directly();
                    co_return std::optional<std::uint32_t>{};
                });
        };
        // 預設視窗由驅動程式自己的執行緒建立並處理訊息：應用程式可對該執行緒掛勾而不攔到自己的訊息，也不需替影片視窗分派。
        // 等待期間只分派同步傳送的訊息（子視窗建立時會通知父視窗），呼叫端佇列中的一般訊息仍留給應用程式。
        const auto create_video_window=[this](const auto& api,GuestMemory& m,GuestScratch& scratch,std::uint32_t device,
                                              std::shared_ptr<mci::AviDevice> video)->service_callback::Task<std::uint32_t>{
            const unsigned unit=x86_?4U:8U;const auto width=static_cast<std::uint8_t>(unit*8);
            const auto handle_of=[this](std::uint64_t value){return x86_?value&UINT32_MAX:value;};
            const auto context=scratch.allocate(24),handles=scratch.allocate(unit*2),message=scratch.allocate(64);
            if(!context || !handles || !message)co_return mci::memory;
            const auto ready=handle_of(co_await api("kernel32.dll","CreateEventW",{0,1,0,0}));
            if(!ready)co_return mci::memory;
            m.store(GuestAddress{context},64,device);
            m.store(GuestAddress{context+8},64,ready);
            m.store(GuestAddress{context+16},64,0);
            const auto thread=handle_of(co_await api("kernel32.dll","CreateThread",
                {0,0,resolve("internal-avi-driver","WindowThread").value,context,0,0}));
            if(thread){
                m.store(GuestAddress{handles},width,ready);
                m.store(GuestAddress{handles+unit},width,thread);
                while(static_cast<std::uint32_t>(co_await api("user32.dll","MsgWaitForMultipleObjectsEx",{2,handles,UINT32_MAX,0x40,4}))==2)
                    (void)co_await api("user32.dll","PeekMessageW",{message,0,0,0,0x00400000});
                (void)co_await api("kernel32.dll","CloseHandle",{thread});
            }
            (void)co_await api("kernel32.dll","CloseHandle",{ready});
            const auto window=m.load(GuestAddress{context+16},64);
            if(!window)co_return thread?mci::create_window:mci::memory;
            const auto entry=mci_state().videos.find(device);
            if(entry==mci_state().videos.end() || entry->second!=video){
                // 建立期間裝置已被其他執行緒關閉。
                (void)co_await api("user32.dll","SendMessageW",{window,mci::video_window_release,0,0});
                co_return mci::invalid_device;
            }
            video->own_window=video->window=window;
            video->presented_frame=UINT64_MAX;
            co_return 0U;
        };
        // 建立預設視窗後完成開啟；建立失敗時裝置一併關閉。
        const auto open_video_window=[&](std::uint32_t device){
            const auto video=bridge.videos.at(device);
            return window_steps(device,[this,device,video,create_video_window](const auto& api,GuestMemory& m,GuestScratch& scratch)
                ->service_callback::Task<std::uint32_t>{
                const auto error=co_await create_video_window(api,m,scratch,device,video);
                if(error)mci_state().videos.erase(device);
                co_return error;
            });
        };
        // 裝置移除後由視窗的擁有執行緒銷毀預設視窗；同步傳送，命令返回時視窗已不存在。
        const auto close_video_windows=[&](std::vector<std::uint64_t> windows){
            return window_steps(id,[this,windows=std::move(windows)](const auto& api,GuestMemory&,GuestScratch&)->service_callback::Task<std::uint32_t>{
                for(const auto window:windows){
                    if(gui_.windows.contains(window))(void)co_await api("user32.dll","SendMessageW",{window,mci::video_window_release,0,0});
                }
                co_return 0U;
            });
        };
        // MCI_PLAY 前顯示預設視窗，再以相同參數重新執行原命令，等待、通知與錯誤碼都沿用同一條播放路徑。
        const auto show_and_repeat=[&](std::shared_ptr<mci::AviDevice> video,bool child){
            std::vector<std::uint64_t> arguments;
            for(unsigned i=0;i<service.arguments;++i)arguments.push_back(arg(i));
            return nested_continuation(state,memory,"MCI 影片播放",
                [this,service,video,child,arguments](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                    const WindowsCall call(s,m,service);
                    video->showing=true;
                    (void)co_await service_callback::call_value(resolve("user32.dll","ShowWindow").value,{video->own_window,child?8U:1U});
                    const auto result=co_await service_callback::call_value(resolve(service.family,service.symbol).value,arguments);
                    video->showing=false;
                    call.return_to(s,result);
                    service_callback::return_directly();
                    co_return std::optional<std::uint32_t>{};
                });
        };
