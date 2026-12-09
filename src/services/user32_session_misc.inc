// user32 的輸入封鎖、工作站／登入程序登記與相容入口（在 invoke_user_session 內展開）。
if(symbol=="BlockInput"){
    // (fBlockIt)：封鎖或解除鍵盤與滑鼠輸入。已被封鎖時再封鎖失敗；只有封鎖者能解除；需要互動式視窗站。
    auto& blocker=gui_input_blocker();auto current=blocker.load();
    if(current && !threads_.items.contains(current)){blocker.store(0);current=0;}
    if(!interactive_station())fail(5);
    else if(u32(0)){if(current)fail(5);else{blocker.store(threads_.current);result=1;}}
    else if(current!=threads_.current)fail(5);
    else{blocker.store(0);result=1;}
    arg.return_to(state,result);return std::nullopt;
}
if(symbol=="DrawAnimatedRects"){
    // (hwnd, idAni, lprcFrom, lprcTo)：繪製視窗標題列的縮放動畫（IDANI_CAPTION 3；IDANI_OPEN 1 也接受）。
    // 動畫依 SPI_GETANIMATION 的 iMinAnimate 決定是否播放；本系統固定關閉最小化動畫，核對參數後直接完成。
    if((u32(1)!=1 && u32(1)!=3) || !arg(2) || !arg(3))fail(87);
    else if(arg(0) && !gui_.windows.contains(arg(0)))fail(1400);
    else{memory.check(GuestAddress{arg(2)},16,Access::Read);memory.check(GuestAddress{arg(3)},16,Access::Read);result=1;}
    arg.return_to(state,result);return std::nullopt;
}
if(symbol=="SetDebugErrorLevel" || symbol=="RegisterSystemThread" || symbol=="LoadLocalFonts"){
    // SetDebugErrorLevel(dwLevel)：文件載明不做任何事。RegisterSystemThread(flags, reserved)：把執行緒標為系統執行緒（關機時不通知），
    // 只對系統程序有意義。LoadLocalFonts()：登入時載入登錄列出的字型，本系統的字型在啟動時已全部登記。三者沒有回傳值。
    arg.return_to(state,0);return std::nullopt;
}
if(symbol=="GetAppCompatFlags" || symbol=="WINNLSGetIMEHotkey"){
    // GetAppCompatFlags(hTask)：16 位元工作的相容旗標，沒有設定時為 0。WINNLSGetIMEHotkey(hwndIme)：Windows 3.1 相容 IME 的熱鍵，沒有登記時為 0。
    arg.return_to(state,0);return std::nullopt;
}
if(symbol=="RegisterLogonProcess" || symbol=="RegisterServicesProcess" || symbol=="SetLogonNotifyWindow" || symbol=="SetWindowStationUser" ||
   symbol=="LockWindowStation" || symbol=="UnlockWindowStation" || symbol=="RegisterUserApiHook" || symbol=="UnregisterUserApiHook"){
    // 只有 Winlogon／服務控制管理員（具 SeTcbPrivilege 的系統程序）能呼叫；一般程序為 ERROR_ACCESS_DENIED。
    fail(5);arg.return_to(state,0);return std::nullopt;
}
if(symbol=="RegisterTasklist"){
    // (hwndTasklist)：登記工作管理員視窗，與 SetTaskmanWindow 相同。
    result=nested_service(state,memory,"user32.dll","SetTaskmanWindow",{arg(0)})?1:0;
    arg.return_to(state,result);return std::nullopt;
}
if(symbol=="IsWindowRedirectedForPrint"){
    // (hwnd)：視窗目前是否因 PrintWindow 被重新導向。PrintWindow 在服務內同步完成繪製，其他時間點查詢都不在重新導向中。
    if(!gui_.windows.contains(arg(0)))fail(1400);
    arg.return_to(state,0);return std::nullopt;
}
if(symbol=="User32InitializeImmEntryTable"){
    // (dwMagic)：imm32 載入時向 user32 登記進入點表；魔數 IMM_INIT_MAGIC 0x19650412 不符時失敗。
    arg.return_to(state,u32(0)==0x19650412U?1U:0U);return std::nullopt;
}
if(symbol=="UserClientDllInitialize"){
    // (hinst, reason, reserved)：user32 的 DllMain；用戶端狀態由引擎在程序啟動時建立。
    arg.return_to(state,1);return std::nullopt;
}
if(symbol=="SetDeskWallpaper"){
    // (lpszFilename)：與 SystemParametersInfoA(SPI_SETDESKWALLPAPER, 0, lpszFilename, 0) 相同。
    result=nested_service(state,memory,"user32.dll","SystemParametersInfoA",{20,0,arg(0),0})?1:0;
    arg.return_to(state,result);return std::nullopt;
}
if(symbol=="DdeGetQualityOfService"){
    // (hwndClient, hwndServer, pqos)：取得 DDE 交談的 SECURITY_QUALITY_OF_SERVICE（12 位元組）。交談沒有以 DdeSetQualityOfService 指定時
    // 為預設值：SecurityImpersonation、靜態追蹤、EffectiveOnly。
    if(!arg(2))fail(87);
    else if((arg(0) && !gui_.windows.contains(arg(0))) || (arg(1) && !gui_.windows.contains(arg(1))))fail(1400);
    else{
        memory.check(GuestAddress{arg(2)},12,Access::Write);
        memory.store(GuestAddress{arg(2)},32,12);memory.store(GuestAddress{arg(2)+4},32,2);memory.store(GuestAddress{arg(2)+8},8,0);memory.store(GuestAddress{arg(2)+9},8,1);memory.store(GuestAddress{arg(2)+10},16,0);
        result=1;
    }
    arg.return_to(state,result);return std::nullopt;
}
if(symbol=="GetInputDesktop"){
    // ()：接收輸入的桌面。互動式視窗站只有一個桌面，即呼叫執行緒的桌面；回傳的 handle 不需要關閉。
    if(!interactive_station())fail(5);
    else result=nested_service(state,memory,"user32.dll","GetThreadDesktop",{nested_service(state,memory,"kernel32.dll","GetCurrentThreadId",{})});
    arg.return_to(state,result);return std::nullopt;
}
