        // DiInstallDriver：套件放入 DriverStore 後綁定符合的 devnode。功能由原生後端提供，不執行 INF 安裝段落與核心驅動；
        // 有宿主硬體的 devnode 維持啟動，SetupAPI 建立的 root 虛擬裝置沒有可載入的原生後端（CM_PROB_DRIVER_FAILED_LOAD）。
        // DiUninstallDriver：解除綁定並移除套件。
        if(name.starts_with("DiInstallDriver") || name.starts_with("DiUninstallDriver")){
            const bool install=name.starts_with("DiInstallDriver");
            const auto failed=[&](std::uint32_t error){last_error_=error;return finish(0);};
            // (hwndParent, InfPath, Flags, NeedReboot)
            const auto flags=static_cast<std::uint32_t>(arg(2));
            if(flags&~(install?0x1aU:0x1U))return failed(1004);
            if(!arg(1))return failed(87);
            if(x86_)return failed(0xe0000235U); // ERROR_IN_WOW64
            if(!administrator())return failed(5);
            std::u16string inf;try{inf=normalized_windows_path(read(arg(1)),runtime_.current_directory);}catch(const std::invalid_argument&){return failed(87);}
            std::u16string published;
            if(install)published=driver_store::stage_package(filesystem_,inf,0).published;
            else {
                const auto lower=folded(inf),directory=folded(std::u16string(driver_store::inf_directory)+u"\\");
                if(lower.starts_with(directory) && lower.find(u'\\',directory.size())==lower.npos){if(const auto info=filesystem_.information(utf16_to_utf8(inf));info.error)return failed(info.error);published=inf;}
                else if(const auto copy=driver_store::published_copy(filesystem_,*driver_store::read_file(filesystem_,inf)))published=*copy;
                else return failed(2);
            }
            if(install){
                // DIIRFLAG_FORCE_INF（2）：已有其他驅動的裝置也換成這個套件；DIIRFLAG_NOBACKUP（0x10）：不把被換掉的驅動記為備份驅動。
                if(const auto error=install_driver_package_on_devices(published,(flags&2U)!=0,!(flags&0x10U)))return failed(error);
            }else{
                const auto oem=folded(driver_store::leaf_of(published));
                refresh_device_configuration(false);
                for(auto& [handle,node]:device_configuration_->nodes){
                    if(node.pending_set || bound_inf(runtime_.registry,registry_file_,node)!=oem)continue;
                    if(const auto error=unbind_device_driver(handle))return failed(error);
                }
                if(!(flags&1U))driver_store::remove_package(filesystem_,published); // DIURFLAG_NO_REMOVE_INF 時保留套件。
            }
            if(arg(3))memory.store(GuestAddress{arg(3)},32,0); // 不需重新開機。
            return finish(1);
        }
        // SetupCopyOEMInf／SetupUninstallOEMInf：驅動套件放入或移出 sandbox DriverStore；需系統管理員權限。
        if(name.starts_with("SetupCopyOEMInf") || name.starts_with("SetupUninstallOEMInf")){
            const auto failed=[&](std::uint32_t error){last_error_=error;return finish(0);};
            if(name.starts_with("SetupUninstallOEMInf")){
                // SetupUninstallOEMInf(InfFileName, Flags, Reserved)：只接受 %windir%\INF 下的 oemN.inf 檔名。
                if(arg(2) || (arg(1)&~1U))return failed(87);const auto file=read(arg(0));const auto lower=folded(file);
                if(!lower.starts_with(u"oem") || !lower.ends_with(u".inf") || lower.size()<8 || !std::all_of(lower.begin()+3,lower.end()-4,[](char16_t c){return c>=u'0' && c<=u'9';}))return failed(87);
                if(!administrator())return failed(5);
                const auto published=std::u16string(driver_store::inf_directory)+u"\\"+file;
                if(const auto info=filesystem_.information(utf16_to_utf8(published));info.error)return failed(info.error);
                // 仍有 devnode 的驅動軟體鍵指向此 INF 時，未強制則不可移除。
                if(!(arg(1)&1U)){
                    refresh_device_configuration(false);RegistryTransaction view(runtime_.registry,registry_file_,nullptr,true);
                    for(const auto& [handle,node]:device_configuration_->nodes){(void)handle;const auto driver=node.properties.find(10);if(driver==node.properties.end())continue;
                        std::u16string key;const auto& bytes=driver->second.second.bytes;for(std::size_t i=0;i+1<bytes.size();i+=2){const auto c=static_cast<char16_t>(bytes[i]|(std::uint16_t{bytes[i+1]}<<8));if(!c)break;key.push_back(c);}
                        const auto values=runtime_.registry.keys.find(folded(std::u16string(1,2)+u"\\system\\currentcontrolset\\control\\class\\"+key));if(values==runtime_.registry.keys.end())continue;
                        const auto inf=values->second.find(u"infpath");if(inf!=values->second.end() && folded(std::u16string(reinterpret_cast<const char16_t*>(inf->second.bytes.data()),inf->second.bytes.size()/2)).starts_with(lower))return failed(0xe000023dU); // ERROR_INF_IN_USE_BY_DEVICES
                    }
                }
                driver_store::remove_package(filesystem_,published);return finish(1);
            }
            // SetupCopyOEMInf(Source, MediaLocation, MediaType, CopyStyle, Destination, DestinationSize, RequiredSize, DestinationComponent)
            if(!arg(0) || arg(2)>2 || (!arg(4) && arg(5)))return failed(87);
            if(!administrator())return failed(5);
            std::u16string source;try{source=normalized_windows_path(read(arg(0)),runtime_.current_directory);}catch(const std::invalid_argument&){return failed(87);}
            const auto style=static_cast<std::uint32_t>(arg(3));const auto staged=driver_store::stage_package(filesystem_,source,style);
            const auto ansi=utf16_to_ansi(staged.published);const auto length=(wide?staged.published.size():ansi.size())+1;
            const auto leaf=wide?staged.published.find_last_of(u'\\')+1:ansi.find_last_of('\\')+1;
            if(arg(6))memory.store(GuestAddress{arg(6)},32,length);
            const bool fits=arg(4) && arg(5)>=length;
            if(fits){auto bytes=wide?utf16_bytes(staged.published):std::vector<std::uint8_t>(ansi.begin(),ansi.end());if(!wide)bytes.push_back(0);memory.write(GuestAddress{arg(4)},bytes);
                if(arg(7))memory.store(GuestAddress{arg(7)},x86_?32:64,arg(4)+leaf*(wide?2U:1U));}
            if(staged.existed && (style&8U))return failed(80); // SP_COPY_NOOVERWRITE：已發佈，回傳既有名稱。
            if(arg(4) && !fits)return failed(122);
            return finish(1);
        }
