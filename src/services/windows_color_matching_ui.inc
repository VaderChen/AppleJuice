// icmui.dll 的色彩管理對話框 SetupColorMatchingA/W(PCOLORMATCHSETUP pcms)（icm.h），由 windows_mscms.cpp 的 invoke_mscms 開頭引入。
// 以共用選取對話框（internal-selection SelectionDialog）依序詢問；清單由既有入口組成（EnumColorProfilesW、OpenColorProfileW／
// GetColorProfileElement、EnumDisplayDevicesW、OpenPrinterW／GetDefaultPrinterW），不另建設定檔模型：
// 1. 色彩管理：啟用、啟用並校樣（模擬目標裝置）、停用；依 CMS_DISABLEICM／CMS_ENABLEPROOFING 標示「目前設定」。
// 2. 螢幕設定檔：與顯示裝置關聯的設定檔（pDisplayName 不是附加到桌面的顯示裝置時用第一個顯示裝置）；沒有關聯時列出螢幕類別
//    'mntr' 的已安裝設定檔，再沒有則用 sRGB 標準設定檔。CMS_SETMONITORPROFILE 且 pMonitorProfile 在清單中時標示為目前設定，否則標示第一個。
// 3. 印表機設定檔：pPrinterName 無法開啟時用預設印表機；清單規則同上（類別 'prtr'）；沒有任何印表機設定檔時輸出空字串。
// 4. 呈現方式：圖片（INTENT_PERCEPTUAL）、校樣（RELATIVE_COLORIMETRIC）、圖形（SATURATION）、符合（ABSOLUTE_COLORIMETRIC），初始值依 CMS_SETRENDERINTENT。
// 5. 校樣時另選目標設定檔（全部已安裝設定檔，依名稱排序；CMS_SETTARGETPROFILE 的設定檔未安裝時改標示印表機設定檔，再不然第一個）
//    與目標呈現方式（CMS_SETPROOFINTENT）。
// 只有一個選項的設定檔清單不另外詢問；清單最多列出 256 個設定檔。CMS_USEDESCRIPTION 時以設定檔描述（ICC 'desc'／'mluc'）顯示，
// 輸出仍是設定檔檔名（其他 ICM 入口使用的名稱）。任一步取消回 FALSE（ERROR_CANCELLED），結構不變。
// 按下確定後寫回 dwFlags（CMS_DISABLEICM、CMS_ENABLEPROOFING、CMS_SETRENDERINTENT、CMS_SETPROOFINTENT；輸入用的旗標保留）、
// 呈現方式與設定檔名稱；停用色彩管理時只寫回 dwFlags。緩衝區不足時截斷並設 CMS_MONITOROVERFLOW／PRINTEROVERFLOW／TARGETOVERFLOW，
// GetLastError 為 ERROR_INSUFFICIENT_BUFFER（回 TRUE，結構已含使用者的選擇）。
// 限制：這個對話框沒有「套用」按鈕，lpfnApplyCallback 依文件只在按下套用時呼叫，因此不會被呼叫；也沒有對話方塊範本，CMS_USEHOOK 的
// lpfnHook 沒有可接收的訊息。CMS_DISABLEINTENT／CMS_DISABLERENDERINTENT（標頭有定義、文件未說明）視為停用呈現方式控制項：不詢問、沿用輸入值。
if(service.family=="icmui.dll"){
    const auto setup=arg(0);const unsigned setup_size=x86_?76U:136U;
    const auto reject=[&](std::uint32_t error){last_error_=error;arg.return_to(state,0);return std::optional<std::uint32_t>{};};
    if(!service_callback::completed(this,threads_.current,service.symbol,state)){
        if(!setup)return reject(87);
        try{
            memory.check(GuestAddress{setup},setup_size,Access::Write);
            // dwSize＝sizeof(COLORMATCHSETUP)、dwVersion＝COLOR_MATCH_VERSION（0x200）。
            if(memory.load(GuestAddress{setup},32)!=setup_size || memory.load(GuestAddress{setup+4},32)!=0x200)return reject(87);
            const auto owner=memory.load(GuestAddress{setup+(x86_?12U:16U)},bits);if(!dialog_owner(owner).has_value())return reject(1400); // 桌面、短控制代碼與跨程序視窗可作擁有者
            if(!native_gui_)return reject(50); // 沒有互動桌面時無法顯示對話框
        }catch(const MemoryFault&){return reject(998);}
    }
    return nested_continuation(state,memory,service.symbol,[this,service,setup,wide](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);
        const unsigned unit=x86_?4U:8U;const auto width=static_cast<std::uint8_t>(unit*8);
        const auto finish=[&](std::uint32_t value,std::uint32_t error){last_error_=error;call.return_to(s,value);return std::optional<std::uint32_t>{};};
        // COLORMATCHSETUP 欄位位移（x86, x64）：dwFlags、hwndOwner、pSourceName、pDisplayName、pPrinterName、dwRenderIntent、dwProofingIntent，
        // 以及螢幕、印表機、目標設定檔的緩衝區與字元數。
        const auto at=[&](unsigned x86_offset,unsigned x64_offset){return setup+(x86_?x86_offset:x64_offset);};
        const auto flags_at=at(8,8),owner_at=at(12,16),source_at=at(16,24),display_at=at(20,32),printer_at=at(24,40),render_at=at(28,48),proof_at=at(32,52);
        const std::array<std::pair<std::uint64_t,std::uint64_t>,3> buffers{{{at(36,56),at(40,64)},{at(44,72),at(48,80)},{at(52,88),at(56,96)}}};
        const auto fold=[](std::u16string value){for(auto& c:value)if(c>=u'a' && c<=u'z')c=static_cast<char16_t>(c-u'a'+u'A');return value;};
        try{
            GuestScratch scratch(*this,m,s);
            const auto api=[&](std::string_view dll,std::string_view symbol){return resolve(dll,symbol).value;};
            const auto read_text=[&](std::uint64_t pointer,std::size_t limit)->std::u16string{
                if(!pointer)return {};
                return wide?read_utf16_truncated(m,GuestAddress{pointer},limit):ansi_to_utf16_lossy(read_ansi(m,pointer,limit));};
            const auto owner=m.load(GuestAddress{owner_at},width);
            const auto input_flags=static_cast<std::uint32_t>(m.load(GuestAddress{flags_at},32));
            const bool use_description=(input_flags&0x200U)!=0,intent_locked=(input_flags&(0x400U|0x800U))!=0;
            const auto source=read_text(m.load(GuestAddress{source_at},width),4096);
            auto display=read_text(m.load(GuestAddress{display_at},width),4096),printer=read_text(m.load(GuestAddress{printer_at},width),4096);
            // CMS_SETMONITORPROFILE 0x10、CMS_SETPRINTERPROFILE 0x20、CMS_SETTARGETPROFILE 0x40：對應緩衝區的內容是初始選擇。
            std::array<std::u16string,3> initial;
            for(unsigned i=0;i<3;++i){
                const auto buffer=m.load(GuestAddress{buffers[i].first},width);const auto count=static_cast<std::uint32_t>(m.load(GuestAddress{buffers[i].second},32));
                if((input_flags&(0x10U<<i)) && buffer && count)initial[i]=read_text(buffer,std::min<std::uint32_t>(count,4096U));
            }
            // 顯示裝置：EnumDisplayDevicesW 列出附加到桌面的介面卡（DISPLAY_DEVICEW 840 位元組：DeviceName@4、StateFlags@324）。
            const auto device=scratch.allocate(840);if(!device)throw std::bad_alloc();
            std::vector<std::u16string> displays;
            for(std::uint32_t index=0;index<16;++index){
                m.store(GuestAddress{device},32,840);
                if(!co_await service_callback::call_value(api("user32.dll","EnumDisplayDevicesW"),{0,index,device,0}))break;
                if(m.load(GuestAddress{device+324},32)&1U)displays.push_back(read_utf16_truncated(m,GuestAddress{device+4},31)); // DISPLAY_DEVICE_ATTACHED_TO_DESKTOP
            }
            if(std::none_of(displays.begin(),displays.end(),[&](const auto& name){return fold(name)==fold(display);}))
                display=displays.empty()?std::u16string(icm_display_device):displays.front();
            // 印表機：pPrinterName 可以開啟時使用，否則用預設印表機；都沒有時為空。
            const auto slot=scratch.allocate(8),count_at=scratch.allocate(4),printer_buffer=scratch.allocate(2*256);if(!slot || !count_at || !printer_buffer)throw std::bad_alloc();
            bool printer_valid=false;
            if(!printer.empty()){
                const auto name=scratch.text(printer);if(!name)throw std::bad_alloc();m.store(GuestAddress{slot},width,0);
                if(co_await service_callback::call_value(api("winspool.drv","OpenPrinterW"),{name,slot,0})){
                    printer_valid=true;(void)co_await service_callback::call(api("winspool.drv","ClosePrinter"),{m.load(GuestAddress{slot},width)});}
            }
            if(!printer_valid){
                printer.clear();m.store(GuestAddress{count_at},32,256);
                if(co_await service_callback::call_value(api("winspool.drv","GetDefaultPrinterW"),{printer_buffer,count_at}))printer=read_utf16_truncated(m,GuestAddress{printer_buffer},255);
            }
            // EnumColorProfilesW(NULL, ENUMTYPE*, buffer, &size, &count)：ENUMTYPE x86 88／x64 96 位元組、dwVersion ENUM_TYPE_VERSION 0x300；
            // ET_DEVICENAME 1（pDeviceName）、ET_CLASS 0x20（dwClass）；兩者皆無時列出全部已安裝的設定檔。結果是檔名的 multi-sz。
            const unsigned enum_size=x86_?88U:96U,device_field=x86_?12U:16U,class_field=(x86_?16U:24U)+20U;
            const auto enumerate=[&](std::u16string device_name,std::uint32_t profile_class)->service_callback::Task<std::vector<std::u16string>>{
                std::vector<std::u16string> names;
                const auto record=scratch.allocate(enum_size),size_at=scratch.allocate(4),name=device_name.empty()?std::uint64_t{}:scratch.text(device_name);
                if(!record || !size_at || (!device_name.empty() && !name))throw std::bad_alloc();
                m.write(GuestAddress{record},std::vector<std::uint8_t>(enum_size));
                m.store(GuestAddress{record},32,enum_size);m.store(GuestAddress{record+4},32,0x300);
                m.store(GuestAddress{record+8},32,!device_name.empty()?1U:profile_class?0x20U:0U);
                if(name)m.store(GuestAddress{record+device_field},width,name);
                if(profile_class)m.store(GuestAddress{record+class_field},32,profile_class);
                m.store(GuestAddress{size_at},32,0);
                (void)co_await service_callback::call_value(api("mscms.dll","EnumColorProfilesW"),{0,record,0,size_at,0});
                const auto needed=static_cast<std::uint32_t>(m.load(GuestAddress{size_at},32));if(needed<4 || needed>1024U*1024U)co_return names;
                const auto list=scratch.allocate(needed);if(!list)throw std::bad_alloc();
                if(!co_await service_callback::call_value(api("mscms.dll","EnumColorProfilesW"),{0,record,list,size_at,0}))co_return names;
                for(std::uint64_t cursor=list,end=list+needed;cursor+2<=end && names.size()<256;){
                    auto item=read_utf16_truncated(m,GuestAddress{cursor},static_cast<std::size_t>((end-cursor)/2));if(item.empty())break;
                    cursor+=(item.size()+1)*2;names.push_back(std::move(item));
                }
                co_return names;
            };
            // 設定檔描述：PROFILE{PROFILE_FILENAME, 檔名, 位元組數} 以 PROFILE_READ、FILE_SHARE_READ、OPEN_EXISTING 開啟後讀 'desc' 元素；
            // textDescriptionType 取 ASCII 描述，multiLocalizedUnicodeType 取第一筆記錄（UTF-16BE）。讀不到時沿用檔名。
            const auto describe=[&](std::u16string file)->service_callback::Task<std::u16string>{
                const auto profile=scratch.allocate(3*unit),name=scratch.text(file),size_at=scratch.allocate(4),reference=scratch.allocate(4);
                if(!profile || !name || !size_at || !reference)throw std::bad_alloc();
                m.store(GuestAddress{profile},32,1);m.store(GuestAddress{profile+unit},width,name);m.store(GuestAddress{profile+2*unit},32,(file.size()+1)*2);
                const auto handle=co_await service_callback::call_value(api("mscms.dll","OpenColorProfileW"),{profile,1,1,3});if(!handle)co_return file;
                std::u16string text;m.store(GuestAddress{size_at},32,0);
                if(co_await service_callback::call_value(api("mscms.dll","GetColorProfileElement"),{handle,0x64657363,0,size_at,0,reference})){
                    const auto needed=static_cast<std::uint32_t>(m.load(GuestAddress{size_at},32));
                    if(needed>=12 && needed<=65536){
                        const auto data=scratch.allocate(needed);if(!data)throw std::bad_alloc();
                        if(co_await service_callback::call_value(api("mscms.dll","GetColorProfileElement"),{handle,0x64657363,0,size_at,data,reference})){
                            std::vector<std::uint8_t> bytes(std::min<std::uint32_t>(needed,static_cast<std::uint32_t>(m.load(GuestAddress{size_at},32))));m.read(GuestAddress{data},bytes);
                            const auto be32=[&](std::size_t offset){return std::uint32_t{bytes[offset]}<<24|std::uint32_t{bytes[offset+1]}<<16|std::uint32_t{bytes[offset+2]}<<8|std::uint32_t{bytes[offset+3]};};
                            if(bytes.size()>=12 && be32(0)==0x64657363){
                                const auto length=be32(8);
                                for(std::size_t i=0;i<length && 12+i<bytes.size() && bytes[12+i];++i)text.push_back(static_cast<char16_t>(bytes[12+i]));
                            }else if(bytes.size()>=28 && be32(0)==0x6d6c7563 && be32(8) && be32(12)>=12){
                                const auto length=be32(20),offset=be32(24);
                                if(offset<=bytes.size() && length<=bytes.size()-offset)
                                    for(std::size_t i=0;i+1<length;i+=2){const auto c=static_cast<char16_t>(bytes[offset+i]<<8|bytes[offset+i+1]);if(!c)break;text.push_back(c);}
                            }
                        }
                    }
                }
                (void)co_await service_callback::call(api("mscms.dll","CloseColorProfile"),{handle});
                co_return text.empty()?file:text;
            };
            const auto choose=[&](std::u16string title,std::u16string prompt,std::vector<std::u16string> labels)->service_callback::Task<std::uint32_t>{
                std::u16string joined;for(const auto& label:labels){joined+=label.substr(0,4096);joined.push_back(0);}
                const auto title_text=scratch.text(title),prompt_text=scratch.text(prompt),label_text=scratch.text(joined);
                if(!title_text || !prompt_text || !label_text)throw std::bad_alloc();
                co_return static_cast<std::uint32_t>(co_await service_callback::call_value(api("internal-selection","SelectionDialog"),{owner,title_text,prompt_text,label_text,labels.size()}));
            };
            // 從清單選一個設定檔：沒有時為空字串、只有一個時不詢問；preferred 在清單中時標示為目前設定（否則第一個）。取消為 std::nullopt。
            const auto pick=[&](std::u16string title,std::u16string prompt,std::vector<std::u16string> files,std::u16string preferred)->service_callback::Task<std::optional<std::u16string>>{
                if(files.empty())co_return std::u16string{};
                if(files.size()==1)co_return files.front();
                std::size_t current=0;for(std::size_t i=0;i<files.size();++i)if(fold(files[i])==fold(preferred)){current=i;break;}
                std::vector<std::u16string> labels;
                for(std::size_t i=0;i<files.size();++i){
                    auto label=files[i];
                    if(use_description){auto text=co_await describe(files[i]);if(text!=files[i])label=text+u"（"+files[i]+u"）";}
                    if(i==current)label+=u"（目前設定）";labels.push_back(std::move(label));
                }
                const auto index=co_await choose(std::move(title),std::move(prompt),std::move(labels));
                if(!index || index>files.size())co_return std::nullopt;
                co_return files[index-1];
            };
            const auto pick_intent=[&](std::u16string title,std::uint32_t current)->service_callback::Task<std::optional<std::uint32_t>>{
                std::vector<std::u16string> labels{u"圖片（感知）",u"校樣（相對色度）",u"圖形（飽和度）",u"符合（絕對色度）"};labels[current]+=u"（目前設定）";
                const auto index=co_await choose(std::move(title),u"請選取色彩轉換的呈現方式。",std::move(labels));
                if(!index || index>4)co_return std::nullopt;
                co_return index-1;
            };
            const auto initial_render=(input_flags&4U)?static_cast<std::uint32_t>(m.load(GuestAddress{render_at},32)):0U;
            const auto initial_proof=((input_flags&2U) && (input_flags&8U))?static_cast<std::uint32_t>(m.load(GuestAddress{proof_at},32)):0U;
            std::uint32_t render=initial_render<4?initial_render:0U,proof=initial_proof<4?initial_proof:0U;
            // 第一步：色彩管理模式。
            std::u16string mode_prompt=u"影像來源："+(source.empty()?std::u16string(u"Windows 預設色彩設定檔（sRGB）"):source)+u"\n螢幕："+display+
                u"\n印表機："+(printer.empty()?std::u16string(u"（沒有印表機）"):printer);
            const unsigned current_mode=(input_flags&1U)?2U:(input_flags&2U)?1U:0U;
            std::vector<std::u16string> modes{u"啟用色彩管理",u"啟用色彩管理並校樣（模擬目標裝置）",u"停用色彩管理"};modes[current_mode]+=u"（目前設定）";
            const auto mode=co_await choose(u"色彩管理",std::move(mode_prompt),std::move(modes));
            if(!mode || mode>3)co_return finish(0,1223); // 取消或關閉：ERROR_CANCELLED，結構不變
            std::uint32_t flags=input_flags&~(1U|2U|4U|8U|0xe0000000U);
            std::array<std::u16string,3> chosen;std::array<bool,3> wanted{};
            if(mode==3)flags|=1U; // CMS_DISABLEICM
            else{
                auto monitors=co_await enumerate(display,0);if(monitors.empty())monitors=co_await enumerate(u"",0x6d6e7472); // 'mntr'
                if(monitors.empty()){
                    // GetStandardColorSpaceProfileW(NULL, LCS_sRGB, buffer, &size)：取檔名部分。
                    const auto path=scratch.allocate(2*260);if(!path)throw std::bad_alloc();m.store(GuestAddress{count_at},32,2*260);
                    if(co_await service_callback::call_value(api("mscms.dll","GetStandardColorSpaceProfileW"),{0,0x73524742,path,count_at})){
                        const auto full=read_utf16_truncated(m,GuestAddress{path},259);const auto slash=full.find_last_of(u'\\');
                        monitors.push_back(slash==full.npos?full:full.substr(slash+1));
                    }
                }
                const auto monitor=co_await pick(u"螢幕設定檔",u"請選取螢幕「"+display+u"」使用的色彩設定檔。",monitors,initial[0]);
                if(!monitor)co_return finish(0,1223);
                std::vector<std::u16string> printers;if(!printer.empty())printers=co_await enumerate(printer,0);
                if(printers.empty())printers=co_await enumerate(u"",0x70727472); // 'prtr'
                const auto printer_profile=co_await pick(u"印表機設定檔",printer.empty()?std::u16string(u"請選取印表機使用的色彩設定檔。"):u"請選取印表機「"+printer+u"」使用的色彩設定檔。",printers,initial[1]);
                if(!printer_profile)co_return finish(0,1223);
                if(!intent_locked){const auto value=co_await pick_intent(u"呈現方式",render);if(!value)co_return finish(0,1223);render=*value;}
                flags|=4U;chosen[0]=*monitor;chosen[1]=*printer_profile;wanted[0]=wanted[1]=true; // CMS_SETRENDERINTENT
                if(mode==2){
                    auto targets=co_await enumerate(u"",0);
                    std::sort(targets.begin(),targets.end(),[&](const auto& left,const auto& right){return fold(left)<fold(right);});
                    const bool installed=std::any_of(targets.begin(),targets.end(),[&](const auto& name){return fold(name)==fold(initial[2]);});
                    const auto target=co_await pick(u"校樣目標設定檔",u"請選取要模擬的目標裝置色彩設定檔。",targets,installed?initial[2]:*printer_profile);
                    if(!target)co_return finish(0,1223);
                    if(!intent_locked){const auto value=co_await pick_intent(u"目標呈現方式",proof);if(!value)co_return finish(0,1223);proof=*value;}
                    flags|=2U|8U;chosen[2]=*target;wanted[2]=true; // CMS_ENABLEPROOFING｜CMS_SETPROOFINTENT
                }
            }
            // 寫回：先編碼並檢查全部緩衝區，再一次寫入，避免寫到一半失敗時結構只改了一部分。
            std::uint32_t error=0;std::vector<std::pair<std::uint64_t,std::vector<std::uint8_t>>> writes;
            for(unsigned i=0;i<3;++i){
                if(!wanted[i])continue;const auto overflow=0x80000000U>>i; // CMS_MONITOROVERFLOW、CMS_PRINTEROVERFLOW、CMS_TARGETOVERFLOW
                const auto buffer=m.load(GuestAddress{buffers[i].first},width);const auto capacity=static_cast<std::uint32_t>(m.load(GuestAddress{buffers[i].second},32));
                const auto& name=chosen[i];
                if(!buffer || !capacity){if(!name.empty()){flags|=overflow;error=122;}continue;}
                bool truncated=false;std::vector<std::uint8_t> bytes;
                if(wide){
                    std::size_t kept=name.size();
                    if(kept>=capacity){kept=capacity-1;if(kept && name[kept-1]>=0xd800U && name[kept-1]<=0xdbffU)--kept;truncated=true;} // 不留下孤立的 high surrogate
                    bytes=utf16_bytes(std::u16string_view(name).substr(0,kept));
                }else{
                    // A 版的字元數是位元組數：整個名稱轉換一次，再取不切開多位元組字元的前綴。
                    auto narrow=utf16_to_ansi(name);
                    if(narrow.size()>=capacity){narrow.resize(ansi_prefix_length(narrow,capacity-1));truncated=true;}
                    bytes.assign(narrow.begin(),narrow.end());bytes.push_back(0);
                }
                if(truncated){flags|=overflow;error=122;}
                m.check(GuestAddress{buffer},bytes.size(),Access::Write);writes.emplace_back(buffer,std::move(bytes));
            }
            for(const auto& [buffer,bytes]:writes)m.write(GuestAddress{buffer},bytes);
            m.store(GuestAddress{flags_at},32,flags);
            if(mode!=3){m.store(GuestAddress{render_at},32,render);if(mode==2)m.store(GuestAddress{proof_at},32,proof);}
            co_return finish(1,error);
        }catch(const MemoryFault&){co_return finish(0,998);}
        catch(const HostCallFault&){co_return finish(0,87);} // A 版字串在上限內沒有結尾 NUL
        catch(const std::invalid_argument&){co_return finish(0,87);}
        catch(const std::bad_alloc&){co_return finish(0,8);}
    });
}
