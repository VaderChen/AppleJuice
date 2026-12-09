    // 列印管理（winspool.drv）：新增／刪除印表機、驅動程式、連接埠、監視器、列印處理器與提供者。包含於 invoke_spooler。
    // 沙盒的列印組態是固定的：一台虛擬印表機、驅動程式 "Win64 PDF"、連接埠 "FILE:"、監視器 "Local Port"、列印處理器 "Win64 PDF"。
    // 流程依 Windows：伺服器名稱 → 參數 → 系統管理員權限 → 目標是否存在。內建項目使用中不可刪除；組態不可擴充（ERROR_NOT_SUPPORTED）。
    {
        const auto base=wide || name.ends_with('A')?name.substr(0,name.size()-1):name;
        const auto administrator=[&]{initialize_tokens();return elevated_administrator(runtime_.token_objects.at(effective_token_id()));};
        const auto same=[](std::u16string left,std::u16string_view right){if(left.size()!=right.size())return false;
            for(std::size_t i=0;i<left.size();++i){auto a=left[i],b=right[i];if(a>=u'A' && a<=u'Z')a=static_cast<char16_t>(a+32);if(b>=u'A' && b<=u'Z')b=static_cast<char16_t>(b+32);if(a!=b)return false;}return true;};
        if(base=="AddPrinter"){
            // (pName, Level 2, PRINTER_INFO_2*) → HANDLE
            if(!local_server(arg(0)))return fail(1801);if(d(1)!=2)return fail(124);if(!arg(2))return fail(87);
            const auto printer=string(memory.load(GuestAddress{arg(2)+unit},width)),port=string(memory.load(GuestAddress{arg(2)+3*unit},width)),driver=string(memory.load(GuestAddress{arg(2)+4*unit},width));
            if(printer.empty() || port.empty() || driver.empty())return fail(87);
            if(!administrator())return fail(5);
            if(!same(driver,u"Win64 PDF"))return fail(1797); // ERROR_UNKNOWN_PRINTER_DRIVER
            if(!same(port,u"FILE:"))return fail(1796); // ERROR_UNKNOWN_PORT
            return fail(50);
        }
        if(name=="DeletePrinter"){
            // (hPrinter)：需要 PRINTER_ACCESS_ADMINISTER。
            if(!printing_)return fail(6);const auto found=printing_->handles.find(arg(0));if(found==printing_->handles.end())return fail(6);
            if(!(found->second.access&4U))return fail(5);return fail(50);
        }
        // 網路印表機連線：沙盒沒有可連線的列印伺服器。
        if(base=="AddPrinterConnection" || base=="DeletePrinterConnection")return fail(arg(0) && !string(arg(0)).empty()?1801U:87U);
        if(name=="ConnectToPrinterDlg")return fail(1223); // (hwnd, Flags)：沒有可瀏覽的網路印表機，視同取消
        if(base=="AddPrinterDriver" || base=="AddPrinterDriverEx" || base=="AddMonitor" || base=="AddPrintProvidor"){
            // (pName, Level, 資訊結構[, dwFileCopyFlags])
            if(!local_server(arg(0)))return fail(1801);if(!arg(2))return fail(87);
            const auto level=d(1);const bool level_ok=base.starts_with("AddPrinterDriver")?(level>=2 && level<=8 && level!=5 && level!=7):base=="AddMonitor"?level==2:(level==1 || level==2);
            if(!level_ok)return fail(124);if(!administrator())return fail(5);return fail(50);
        }
        if(base=="UploadPrinterDriverPackage"){
            // (pszServer, pszInfPath, pszEnvironment, dwFlags, hwnd, pszDestInfPath, pcchDestInfPath) → HRESULT
            if(!arg(1) || !arg(6))return finish(0x80070057U);if(!local_server(arg(0)))return finish(0x80070709U);
            return finish(administrator()?0x80070032U:0x80070005U);
        }
        if(base=="AddPort" || base=="ConfigurePort" || base=="DeletePort"){
            // (pName, hWnd, pMonitorName｜pPortName)
            if(!local_server(arg(0)))return fail(1801);const auto target=string(arg(2));if(target.empty())return fail(87);
            if(!administrator())return fail(5);
            if(base=="AddPort")return fail(same(target,u"Local Port")?1223U:3000U); // 需要輸入連接埠名稱的對話框（視同取消）／ERROR_UNKNOWN_PRINT_MONITOR
            if(!same(target,u"FILE:"))return fail(1796);
            return fail(base=="DeletePort"?170U:50U); // ERROR_BUSY：連接埠正由印表機使用；FILE: 沒有可設定的項目
        }
        if(base=="AddPortEx"){
            // (pName, Level, PORT_INFO_1｜PORT_INFO_FF*, pMonitorName)
            if(!local_server(arg(0)))return fail(1801);if(d(1)!=1 && d(1)!=0xffffffffU)return fail(124);if(!arg(2) || !arg(3))return fail(87);
            if(!administrator())return fail(5);return fail(same(string(arg(3)),u"Local Port")?50U:3000U);
        }
        if(base=="AddPrintProcessor"){
            // (pName, pEnvironment, pPathName, pPrintProcessorName)
            if(!local_server(arg(0)))return fail(1801);if(!environment_ok(arg(1),false))return fail(1805);if(!arg(2) || !arg(3))return fail(87);
            if(!administrator())return fail(5);return fail(same(string(arg(3)),u"Win64 PDF")?3005U:50U); // ERROR_PRINT_PROCESSOR_ALREADY_INSTALLED
        }
        if(base=="DeleteMonitor" || base=="DeletePrintProcessor" || base=="DeletePrintProvidor" || base=="DeletePrinterDriver" || base=="DeletePrinterDriverEx"){
            // (pName, pEnvironment, 名稱[, dwDeleteFlag, dwVersionFlag])
            if(!local_server(arg(0)))return fail(1801);if(!environment_ok(arg(1),false))return fail(1805);const auto target=string(arg(2));if(target.empty())return fail(87);
            if(!administrator())return fail(5);
            if(base=="DeleteMonitor")return fail(same(target,u"Local Port")?3008U:3000U); // ERROR_PRINT_MONITOR_IN_USE／ERROR_UNKNOWN_PRINT_MONITOR
            if(base=="DeletePrintProcessor")return fail(same(target,u"Win64 PDF")?170U:1798U); // 使用中／ERROR_UNKNOWN_PRINTPROCESSOR
            if(base=="DeletePrintProvidor")return fail(87); // 沒有額外安裝的列印提供者
            return fail(same(target,u"Win64 PDF")?3001U:1797U); // ERROR_PRINTER_DRIVER_IN_USE／ERROR_UNKNOWN_PRINTER_DRIVER
        }
        if(base=="AdvancedDocumentProperties"){
            // (hWnd, hPrinter, pDeviceName, pDevModeOutput, pDevModeInput)：驅動程式沒有進階設定頁；輸出為 NULL 時回 DEVMODE 大小，否則把輸入設定（或目前設定）寫到輸出。
            const auto symbol=wide?"DocumentPropertiesW":"DocumentPropertiesA";
            const auto mode=(arg(3)?2U:0U)|(arg(3) && arg(4)?8U:0U);
            return finish(nested_service(state,memory,"winspool.drv",symbol,{arg(0),arg(1),arg(2),arg(3),arg(4),mode}));
        }
        if(name=="PrinterProperties"){
            // (hWnd, hPrinter)：沒有印表機內容對話框，視同取消。
            if(!printing_ || !printing_->handles.contains(arg(1)))return fail(6);return fail(1223);
        }
        // XcvData 需要以 OpenPrinter(",XcvMonitor …"／",XcvPort …") 開啟的 handle；此類 handle 不提供。
        if(name=="XcvDataW"){if(arg(7))memory.store(GuestAddress{arg(7)},32,6);return fail(6);}
    }
