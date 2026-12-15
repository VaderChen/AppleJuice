// setupapi 類別圖示：SetupDiGetClassImageList(Ex)／GetClassImageIndex／DestroyClassImageList、GetClassBitmapIndex、LoadClassIcon、
// DrawMiniIcon，以及 SetupDiCancelDriverInfoSearch。
// 迷你圖示索引沿用 Windows 文件的預先定義值（電腦／系統 0、顯示卡／監視器 2、網路介面卡 3、滑鼠 5、鍵盤 6、音效 8、FDC／HDC 9、連接埠 10、
// 印表機 14、網路通訊協定 15、用戶端 16、服務 17、未知 18）；其餘類別使用 1、4、7、11～13 與 19 以後的索引。圖像取自 macOS 原生 Shell 圖示
// （與 SHGetStockIconInfo 同一路徑），不隨附 Windows 的圖示資源。類別機碼（Control\Class\{GUID}）的 Icon 值優先：負值是預先定義索引、
// 正值是類別安裝程式 DLL（Installer32，其次 EnumPropPages32）的圖示資源 ID（1 保留）；沒有 Icon 值時依類別 GUID 對照引擎內建類別。
// Icon 值無效或類別不明時使用未知類別的圖示。
if(name.starts_with("SetupDiGetClassImageList") || name=="SetupDiGetClassImageIndex" || name=="SetupDiDestroyClassImageList" ||
   name=="SetupDiGetClassBitmapIndex" || name=="SetupDiLoadClassIcon" || name=="SetupDiDrawMiniIcon" || name=="SetupDiCancelDriverInfoSearch"){
    if(name=="SetupDiCancelDriverInfoSearch"){
        // (DeviceInfoSet)：驅動程式清單在 SetupDiBuildDriverInfoList 單次呼叫內同步建立完成，其他執行緒觀察不到進行中的搜尋；
        // 依文件，沒有可終止的搜尋時回 FALSE 與 ERROR_INVALID_HANDLE（無效的集合亦同）。
        last_error_=6;return finish(0);
    }
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    constexpr std::int32_t unknown_index=18;constexpr std::uint32_t no_device_icon=0xe0000229U; // ERROR_NO_DEVICE_ICON
    // 迷你圖示索引 → 原生 Shell 內建圖示（SHSTOCKICONID）。
    static constexpr std::array<std::uint32_t,26> images{
        94,8,94,103,11,106,106,6,71,8,     // 0 電腦／系統、1 磁碟、2 顯示、3 網路介面卡、4 光碟、5 滑鼠、6 鍵盤、7 軟碟、8 音效、9 FDC／HDC
        106,103,106,94,16,17,17,17,23,100, // 10 連接埠、11 數據機、12 HID／USB、13 處理器、14 印表機、15～17 網路元件、18 未知、19 影像裝置
        101,82,95,81,77,102};              // 20 相機、21 軟體裝置、22 電池、23 智慧卡讀卡機、24 安全性裝置、25 可攜式裝置
    struct ClassIcon{std::u16string_view guid;std::int32_t index;};
    static constexpr ClassIcon classes[]{
        {u"{4d36e966-e325-11ce-bfc1-08002be10318}",0},{u"{4d36e97d-e325-11ce-bfc1-08002be10318}",0},
        {u"{4d36e967-e325-11ce-bfc1-08002be10318}",1},{u"{71a27cdd-812a-11d0-bec7-08002be2092f}",1},
        {u"{4d36e968-e325-11ce-bfc1-08002be10318}",2},{u"{4d36e96e-e325-11ce-bfc1-08002be10318}",2},
        {u"{4d36e972-e325-11ce-bfc1-08002be10318}",3},{u"{e0cbf06c-cd8b-4647-bb8a-263b43f0f974}",3},
        {u"{4d36e965-e325-11ce-bfc1-08002be10318}",4},{u"{4d36e96f-e325-11ce-bfc1-08002be10318}",5},
        {u"{4d36e96b-e325-11ce-bfc1-08002be10318}",6},{u"{4d36e980-e325-11ce-bfc1-08002be10318}",7},
        {u"{4d36e96c-e325-11ce-bfc1-08002be10318}",8},{u"{c166523c-fe0c-4a94-a586-f1a80cfbbf3e}",8},
        {u"{4d36e969-e325-11ce-bfc1-08002be10318}",9},{u"{4d36e96a-e325-11ce-bfc1-08002be10318}",9},{u"{4d36e97b-e325-11ce-bfc1-08002be10318}",9},
        {u"{4d36e978-e325-11ce-bfc1-08002be10318}",10},{u"{4d36e96d-e325-11ce-bfc1-08002be10318}",11},
        {u"{745a17a0-74d3-11d0-b6fe-00a0c90f57da}",12},{u"{36fc9e60-c465-11cf-8056-444553540000}",12},
        {u"{50127dc3-0f36-415e-a6cc-4cb3be910b65}",13},
        {u"{4d36e979-e325-11ce-bfc1-08002be10318}",14},{u"{1ed2bbf9-11f0-4084-b21f-ad83a8e6dcdc}",14},
        {u"{4d36e975-e325-11ce-bfc1-08002be10318}",15},{u"{4d36e973-e325-11ce-bfc1-08002be10318}",16},{u"{4d36e974-e325-11ce-bfc1-08002be10318}",17},
        {u"{6bdd1fc6-810f-11d0-bec7-08002be2092f}",19},{u"{ca3e7ab9-b4c3-4ae6-8251-579ef933890f}",20},
        {u"{62f9c741-b25a-46ce-b54c-9bccce08b6f2}",21},{u"{72631e54-78a4-11d0-bcf7-00aa00b7b32a}",22},
        {u"{50dd5230-ba8a-11d1-bf5d-0000f805f530}",23},{u"{d94ee5d8-d189-4994-83d2-f68d7d41b0e6}",24},
        {u"{eec5ad98-8080-425f-922a-dabf3de3f69a}",25},
    };
    const std::u16string class_root=std::u16string(1,2)+u"\\system\\currentcontrolset\\control\\class\\";
    const auto registry_value=[&](const std::u16string& key,std::u16string_view value)->const RegistryValue*{
        const auto found=runtime_.registry.keys.find(key);if(found==runtime_.registry.keys.end())return nullptr;
        const auto entry=found->second.find(std::u16string(value));return entry==found->second.end()?nullptr:&entry->second;};
    const auto registry_text=[&](const std::u16string& key,std::u16string_view value)->std::optional<std::u16string>{
        const auto* data=registry_value(key,value);if(!data || (data->type!=1 && data->type!=2) || data->bytes.size()%2)return std::nullopt;
        std::u16string text;for(std::size_t i=0;i<data->bytes.size();i+=2){const auto c=static_cast<char16_t>(data->bytes[i]|(std::uint16_t{data->bytes[i+1]}<<8));if(!c)break;text.push_back(c);}
        return text;};
    // Icon 值：REG_SZ 的十進位整數（可帶負號）或 REG_DWORD；無法解析時視為無效（回傳 0）。
    const auto registry_icon=[&](const std::u16string& key)->std::optional<std::int32_t>{
        const auto* data=registry_value(key,u"icon");if(!data)return std::nullopt;
        if(data->type==4 && data->bytes.size()==4)return static_cast<std::int32_t>(data->bytes[0]|(std::uint32_t{data->bytes[1]}<<8)|(std::uint32_t{data->bytes[2]}<<16)|(std::uint32_t{data->bytes[3]}<<24));
        const auto text=registry_text(key,u"icon");if(!text)return 0;
        std::size_t at=0;while(at<text->size() && ((*text)[at]==u' ' || (*text)[at]==u'\t'))++at;
        const bool negative=at<text->size() && (*text)[at]==u'-';if(negative)++at;
        std::int64_t value=0;bool digits=false;
        for(;at<text->size() && (*text)[at]>=u'0' && (*text)[at]<=u'9';++at){digits=true;value=value*10+((*text)[at]-u'0');if(value>INT32_MAX)return 0;}
        return digits?static_cast<std::int32_t>(negative?-value:value):0;};
    struct Resolved{bool has_mini{};std::int32_t mini{unknown_index};std::u16string dll;std::int32_t resource{};};
    // 類別 GUID（已摺疊的 {xxxxxxxx-...} 形式）→ 圖示來源；registry 需在呼叫前以唯讀交易取得最新內容。
    const auto resolve_text=[&](const std::u16string& guid)->Resolved{
        Resolved result;const auto key=class_root+guid;
        if(const auto icon=registry_icon(key)){
            if(*icon<0 && -static_cast<std::int64_t>(*icon)<static_cast<std::int64_t>(images.size())){result.has_mini=true;result.mini=-*icon;}
            else if(*icon>1){
                auto dll=registry_text(key,u"installer32");if(!dll || dll->empty())dll=registry_text(key,u"enumproppages32");
                if(dll){
                    auto path=dll->substr(0,dll->find(u','));
                    while(!path.empty() && (path.back()==u' ' || path.back()==u'"'))path.pop_back();
                    std::size_t first=0;while(first<path.size() && (path[first]==u' ' || path[first]==u'"'))++first;path.erase(0,first);
                    if(!path.empty() && path.find(u'\\')==path.npos && path.find(u'/')==path.npos && path.find(u':')==path.npos)path=std::u16string(windows_system_directory)+u"\\"+path;
                    if(!path.empty()){result.dll=std::move(path);result.resource=*icon;}
                }
            }
            return result; // Icon 值無效時使用預設（未知類別）圖示。
        }
        for(const auto& item:classes)if(item.guid==guid){result.has_mini=true;result.mini=item.index;break;}
        return result;};
    const auto guid_at=[&](std::uint64_t pointer){std::array<std::uint8_t,16> guid{};memory.read(GuestAddress{pointer},guid);return guid_name(guid);};
    // 原生圖示依（Shell 圖示, 大小）快取宿主端影像；每次交給客體的 HICON 都是新的副本。
    const auto native_icon=[&](std::int32_t index,std::uint32_t size)->GuiIcon{
        const auto stock=images[index>=0 && static_cast<std::size_t>(index)<images.size()?static_cast<std::size_t>(index):static_cast<std::size_t>(unknown_index)];
        const auto key=std::pair{stock,size};
        if(const auto cached=setup_class_icon_cache_.find(key);cached!=setup_class_icon_cache_.end())return cached->second;
        auto icon=native_stock_icon(stock,size);if(!icon)icon=native_stock_icon(images[unknown_index],size);
        if(!icon)throw std::invalid_argument("原生 Shell 圖示不可用");
        resize_icon(*icon,size,size);icon->is_icon=true;finish_icon(*icon);
        if(setup_class_icon_cache_.size()<64)setup_class_icon_cache_.emplace(key,*icon);
        return std::move(*icon);};
    const auto dll_icon=[&](const Resolved& source,std::uint32_t size)->std::optional<GuiIcon>{
        if(source.dll.empty())return std::nullopt;
        try{
            const auto file=filesystem_.open(utf16_to_utf8(source.dll));if(file.error || !file.bytes)return std::nullopt;
            IconSource icons(*file.bytes);const auto at=icons.index(-source.resource);if(at>=icons.count())return std::nullopt;
            auto icon=icons.extract(at,size,size);icon.is_icon=true;finish_icon(icon);return icon;
        }catch(const std::invalid_argument&){return std::nullopt;}};
    try{
        if(name=="SetupDiDrawMiniIcon"){
            // (hdc, RECT rc〔x86 以值傳遞、x64 以指標〕, MiniIconIndex, Flags)：LOWORD 為旗標。DMI_MASK（1）只畫遮罩；DMI_BKCOLOR（2）以 HIWORD 的
            // 系統色彩索引作背景，否則 COLOR_WINDOW；DMI_USERECT（4）把圖示拉伸到整個 rc，否則 16×16 靠左並垂直置中。
            // 回傳文字應開始的位置（相對 rc 左緣：圖示寬度加 2 像素間距），失敗回 0。
            const auto index=static_cast<std::int32_t>(arg(2));const auto flags=static_cast<std::uint32_t>(arg(3));
            if(!arg(0) || !arg(1) || index<0 || static_cast<std::size_t>(index)>=images.size())return finish(0);
            std::array<std::int32_t,4> rc{};for(unsigned i=0;i<4;++i)rc[i]=static_cast<std::int32_t>(memory.load(GuestAddress{arg(1)+4U*i},32));
            const bool stretch=(flags&4U)!=0,mask=(flags&1U)!=0;
            std::int64_t x=rc[0],y=rc[1],width=16,height=16;
            if(stretch){width=std::int64_t{rc[2]}-rc[0];height=std::int64_t{rc[3]}-rc[1];if(width<=0 || height<=0 || width>4096 || height>4096)return finish(0);}
            else y=rc[1]+(std::int64_t{rc[3]}-rc[1]-16)/2;
            const auto signed_arg=[](std::int64_t value){return static_cast<std::uint64_t>(value);};
            if(!mask){
                const auto color=(flags&2U)?(flags>>16):5U; // COLOR_WINDOW
                const auto brush=nested_service(state,memory,"user32.dll","GetSysColorBrush",{color});
                if(brush){
                    GuestScratch scratch(*this,memory,state);const auto cell=scratch.allocate(16);if(!cell)return finish(0);
                    const std::array<std::int64_t,4> box{x,y,x+width,y+height};for(unsigned i=0;i<4;++i)memory.store(GuestAddress{cell+4U*i},32,static_cast<std::uint32_t>(box[i]));
                    (void)nested_service(state,memory,"user32.dll","FillRect",{arg(0),cell,brush});
                }
            }
            const auto size=static_cast<std::uint32_t>(std::clamp<std::int64_t>(std::max(width,height),16,256));
            const auto icon=store_gui_icon(native_icon(index,size));if(!icon)return finish(0);
            const auto drawn=nested_service(state,memory,"user32.dll","DrawIconEx",{arg(0),signed_arg(x),signed_arg(y),icon,signed_arg(width),signed_arg(height),0,0,mask?1U:3U}); // DI_MASK／DI_NORMAL
            (void)nested_service(state,memory,"user32.dll","DestroyIcon",{icon});
            return finish((drawn&UINT32_MAX)?static_cast<std::uint64_t>(width+2):0);
        }
        RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);
        if(transaction.error && transaction.error!=2){last_error_=transaction.error;return finish(0);}
        if(name=="SetupDiGetClassBitmapIndex"){
            // (ClassGuid 可為 NULL, MiniIconIndex)：類別沒有迷你圖示（含 NULL 與 DLL 圖示）時寫入未知類別的索引並回 FALSE／ERROR_NO_DEVICE_ICON。
            if(!arg(1)){last_error_=87;return finish(0);}
            memory.check(GuestAddress{arg(1)},4,Access::Write);
            const auto source=arg(0)?resolve_text(guid_at(arg(0))):Resolved{};
            memory.store(GuestAddress{arg(1)},32,static_cast<std::uint32_t>(source.has_mini?source.mini:unknown_index));
            if(!source.has_mini){last_error_=no_device_icon;return finish(0);}
            last_error_=0;return finish(1);
        }
        if(name=="SetupDiLoadClassIcon"){
            // (ClassGuid, LargeIcon 可為 NULL, MiniIconIndex 可為 NULL)：大圖示 32×32，由呼叫端 DestroyIcon；類別無效或 Icon 值無效時取預設圖示。
            // DLL 圖示的類別沒有迷你圖示，MiniIconIndex 回未知類別的索引。
            if(arg(1))memory.check(GuestAddress{arg(1)},unit,Access::Write);
            if(arg(2))memory.check(GuestAddress{arg(2)},4,Access::Write);
            const auto source=arg(0)?resolve_text(guid_at(arg(0))):Resolved{};
            if(arg(1)){
                auto icon=dll_icon(source,32);if(!icon)icon=native_icon(source.has_mini?source.mini:unknown_index,32);
                const auto handle=store_gui_icon(std::move(*icon));if(!handle){last_error_=8;return finish(0);}
                memory.store(GuestAddress{arg(1)},bits,handle);
            }
            if(arg(2))memory.store(GuestAddress{arg(2)},32,static_cast<std::uint32_t>(source.has_mini?source.mini:unknown_index));
            last_error_=0;return finish(1);
        }
        // SP_CLASSIMAGELIST_DATA：cbSize（x86 12／x64 24）、ImageList、Reserved（本實作存放類別影像清單紀錄的識別碼）。
        if(!arg(0)){last_error_=87;return finish(0);}
        if(memory.load(GuestAddress{arg(0)},32)!=3U*unit){last_error_=1784;return finish(0);} // ERROR_INVALID_USER_BUFFER
        if(name.starts_with("SetupDiGetClassImageList")){
            // (ClassImageListData, MachineName, Reserved)：只支援本機；先放預先定義的迷你圖示（索引與 SetupDiGetClassBitmapIndex 相同），
            // 再附加 Icon 為 DLL 資源的已安裝類別。
            if(name!="SetupDiGetClassImageList"){
                if(arg(2)){last_error_=87;return finish(0);}
                if(arg(1) && !read(arg(1)).empty()){last_error_=50;return finish(0);}
            }
            memory.check(GuestAddress{arg(0)},3U*unit,Access::Write);
            if(gui_.image_lists.size()>=4096 || setup_class_image_lists_.size()>=256){last_error_=8;return finish(0);}
            GuiImageList list;list.width=list.height=16;list.flags=0x21; // ILC_COLOR32｜ILC_MASK
            for(std::size_t i=0;i<images.size();++i)list.images.push_back(native_icon(static_cast<std::int32_t>(i),16));
            std::map<std::u16string,std::int32_t> extra;
            for(auto it=runtime_.registry.keys.lower_bound(class_root);it!=runtime_.registry.keys.end() && it->first.starts_with(class_root) && list.images.size()<1024;++it){
                const auto guid=it->first.substr(class_root.size());if(guid.empty() || guid.find(u'\\')!=guid.npos)continue;
                const auto source=resolve_text(guid);if(source.dll.empty())continue;
                if(auto icon=dll_icon(source,16)){extra.emplace(guid,static_cast<std::int32_t>(list.images.size()));list.images.push_back(std::move(*icon));}
            }
            list.initialize_capacity(static_cast<std::uint32_t>(list.images.size()),4);
            const auto handle=gui_.next_object++;gui_.image_lists.emplace(handle,std::move(list));
            const auto record=next_setup_class_image_list_++;setup_class_image_lists_.emplace(record,std::move(extra));
            memory.store(GuestAddress{arg(0)+unit},bits,handle);memory.store(GuestAddress{arg(0)+2U*unit},bits,record);
            last_error_=0;return finish(1);
        }
        const auto list=memory.load(GuestAddress{arg(0)+unit},bits);const auto record=setup_class_image_lists_.find(memory.load(GuestAddress{arg(0)+2U*unit},bits));
        if(!list || record==setup_class_image_lists_.end()){last_error_=87;return finish(0);}
        if(name=="SetupDiDestroyClassImageList"){
            (void)nested_service(state,memory,"comctl32.dll","ImageList_Destroy",{list});setup_class_image_lists_.erase(record);
            last_error_=0;return finish(1);
        }
        // SetupDiGetClassImageIndex(ClassImageListData, ClassGuid, ImageIndex)：不明類別回未知類別的索引。
        if(!arg(2)){last_error_=87;return finish(0);}
        memory.check(GuestAddress{arg(2)},4,Access::Write);
        std::int32_t index=unknown_index;
        if(arg(1)){
            const auto guid=guid_at(arg(1));
            if(const auto found=record->second.find(guid);found!=record->second.end())index=found->second;
            else if(const auto source=resolve_text(guid);source.has_mini)index=source.mini;
        }
        memory.store(GuestAddress{arg(2)},32,static_cast<std::uint32_t>(index));last_error_=0;return finish(1);
    }catch(const std::invalid_argument&){last_error_=no_device_icon;return finish(0);}
}
