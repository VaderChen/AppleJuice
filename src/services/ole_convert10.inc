// 包含於 windows_ole_misc.cpp：OleConvertOLESTREAMToIStorage(Ex)／OleConvertIStorageToOLESTREAM(Ex)，OLE 1.0 物件串流與 OLE 2.0 複合儲存互轉。
// 格式依 [MS-OLEDS]：
// - OLE 1.0（2.2）：ObjectHeader（OLEVersion、FormatID 1 連結／2 內嵌、ClassName／TopicName／ItemName 為 LengthPrefixedAnsiString），
//   內嵌為 NativeDataSize＋NativeData，連結為 NetworkName＋Reserved＋LinkUpdateOption；之後是展示物件：PresentationObjectHeader
//   （FormatID 0 表示沒有展示，5 後接 ClassName），"METAFILEPICT"／"BITMAP"／"DIB" 為標準展示（Width、Height×-1、PresentationDataSize，
//   中繼檔另有 8 位元組 METAFILEPICT16），其他類別名稱為剪貼簿格式展示（標準格式值，或 0 後接已登錄格式名稱）。
// - OLE 2.0（2.3）：\1Ole（OLEStream：版本 0x02000001、旗標 1＝連結，連結另含來源 moniker 與類別 CLSID）、\1CompObj（WriteFmtUserTypeStg）、
//   \1Ole10Native（NativeDataSize＋NativeData）、\2OlePres000（剪貼簿格式、目標裝置、DVASPECT_CONTENT、lindex -1、寬高與資料）。
// 轉換規則：
// - OLE 1.0 → 2.0：內嵌原生資料本身是複合檔（OLE 2 物件以 OleConvertIStorageToOLESTREAM 轉出者）時直接複製該儲存；否則寫類別
//   （CLSIDFromProgID(ClassName)，未登錄為 CLSID_NULL；連結為 CLSID_StdOleLink）、CompObj（剪貼簿格式為以 ClassName 登錄的格式）、\1Ole、
//   \1Ole10Native 與 \2OlePres000（BITMAP 經 GDI 轉成 24 位元 DIB）。沒有展示時回 CONVERT10_S_NO_PRESENTATION。
//   Ex 版不寫展示串流，改由 pcfFormat／寬高／大小與 STGMEDIUM（TYMED_NULL 配置 HGLOBAL 並改為 TYMED_HGLOBAL，TYMED_ISTREAM 寫入串流）傳回。
// - OLE 2.0 → 1.0：類別名稱取 ProgIDFromCLSID，否則 CompObj 的已登錄剪貼簿格式名稱；有 \1Ole10Native 時以其內容為原生資料，
//   否則把整個儲存序列化成複合檔當原生資料；連結物件從 \1Ole 的絕對來源 moniker 取顯示名稱（第一個 '!' 前為檔案、後為項目）。
//   展示取自 \2OlePres000（Ex 版取自參數的 HGLOBAL／IStream 序列化資料）；小畫家（PBrush）物件依 Windows 行為不附展示。
// 限制：目標裝置只寫入 \2OlePres000（OLE 1.0 沒有對應欄位）；連結的 NetworkName 一律為空字串。
std::optional<std::uint32_t> WindowsServices::invoke_ole_convert10(GuestState& entry_state,GuestMemory& entry_memory,const WindowsServiceDescriptor& service){
    return nested_continuation(entry_state,entry_memory,"OleConvert",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        using service_callback::Task;
        const WindowsCall call(s,m,service);const std::string_view name=service.symbol;
        const unsigned unit=x86_?4U:8U;const auto width=static_cast<std::uint8_t>(unit*8);
        constexpr std::uint32_t invalid_arg=0x80070057U,out_of_memory=0x8007000eU,get_error=0x800401c0U,put_error=0x800401c1U,stream_format=0x800401c2U,
            bitmap_error=0x800401c3U,storage_format=0x800401c4U,no_presentation=0x000401c0U,file_not_found=0x80030002U,
            dv_e_stgmedium=0x80040066U,dv_e_tymed=0x80040069U;
        constexpr std::size_t data_limit=std::size_t{256}<<20,chunk_size=65536;
        constexpr std::array<std::uint8_t,8> compound_signature{0xd0,0xcf,0x11,0xe0,0xa1,0xb1,0x1a,0xe1};
        constexpr WindowsGuid std_ole_link{0x00,0x03,0x00,0x00,0x00,0x00,0x00,0x00,0xc0,0x00,0x00,0x00,0x00,0x00,0x00,0x46};
        constexpr WindowsGuid iid_moniker{0x0f,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xc0,0x00,0x00,0x00,0x00,0x00,0x00,0x46};
        const bool to_storage=name.starts_with("OleConvertOLESTREAMToIStorage"),extended=name.ends_with("Ex");
        std::uint32_t result=0;
        GuestScratch temporary(*this,m,s);
        const auto entry=[&](std::string_view dll,std::string_view symbol){return resolve(dll,symbol).value;};
        const auto handle=[&](std::uint64_t value){return x86_?value&UINT32_MAX:value;};
        const auto method=[&](std::uint64_t object,unsigned index){return m.load(GuestAddress{m.load(GuestAddress{object},width)+std::uint64_t{index}*unit},width);};
        const auto failed=[](std::uint32_t hr){return (hr&0x80000000U)!=0;};
        const auto put32=[](std::vector<std::uint8_t>& out,std::uint32_t value){for(unsigned i=0;i<4;++i)out.push_back(static_cast<std::uint8_t>(value>>(i*8)));};
        const auto put16=[](std::vector<std::uint8_t>& out,std::uint16_t value){out.push_back(static_cast<std::uint8_t>(value));out.push_back(static_cast<std::uint8_t>(value>>8));};
        const auto get32=[](const std::vector<std::uint8_t>& data,std::size_t at)->std::uint32_t{
            return std::uint32_t{data[at]}|(std::uint32_t{data[at+1]}<<8)|(std::uint32_t{data[at+2]}<<16)|(std::uint32_t{data[at+3]}<<24);};
        // LengthPrefixedAnsiString：長度含結尾 NUL，空字串長度 0。
        // 與 WideCharToMultiByte(CP_ACP, 0) 相同：孤立 surrogate 換成 U+FFFD，不使轉換失敗（UTF-8 碼頁時 utf16_to_ansi 是嚴格轉換）。
        const auto put_text=[&](std::vector<std::uint8_t>& out,std::u16string_view text){
            if(text.empty()){put32(out,0);return;}std::u16string safe(text);replace_lone_surrogates(safe);
            const auto bytes=utf16_to_ansi(safe);put32(out,static_cast<std::uint32_t>(bytes.size()+1));
            out.insert(out.end(),bytes.begin(),bytes.end());out.push_back(0);};
        const auto ansi_text=[&](const std::vector<std::uint8_t>& bytes){std::size_t end=0;while(end<bytes.size() && bytes[end])++end;
            return ansi_to_utf16_lossy(std::string_view(reinterpret_cast<const char*>(bytes.data()),end));};
        try{
            const auto chunk=temporary.allocate(chunk_size),cells=temporary.allocate(96),stat=temporary.allocate(96);
            if(!chunk || !cells || !stat)throw std::bad_alloc();
            const auto cell=[&](unsigned index){const auto at=cells+std::uint64_t{index}*8;m.store(GuestAddress{at},64,0);return at;};
            const auto api=[&](std::string_view dll,std::string_view symbol,std::vector<std::uint64_t> arguments)->Task<std::uint32_t>{
                co_return co_await service_callback::call(entry(dll,symbol),std::move(arguments));};
            const auto api_value=[&](std::string_view dll,std::string_view symbol,std::vector<std::uint64_t> arguments)->Task<std::uint64_t>{
                co_return handle(co_await service_callback::call_value(entry(dll,symbol),std::move(arguments)));};
            const auto com=[&](std::uint64_t object,unsigned index,std::vector<std::uint64_t> arguments)->Task<std::uint32_t>{
                arguments.insert(arguments.begin(),object);co_return co_await service_callback::call(method(object,index),std::move(arguments));};
            const auto release=[&](std::uint64_t object)->Task<std::uint32_t>{if(!object)co_return 0;co_return co_await com(object,2,{});};
            const auto text=[&](std::u16string_view value){const auto at=temporary.text(value);if(!at)throw std::bad_alloc();return at;};
            // x86 的 LARGE_INTEGER 以兩格傳遞。
            const auto seek=[&](std::uint64_t stream,std::uint32_t origin,std::uint64_t position_out)->Task<std::uint32_t>{
                co_return co_await com(stream,5,x86_?std::vector<std::uint64_t>{0,0,origin,position_out}:std::vector<std::uint64_t>{0,origin,position_out});};
            // ── OLESTREAM（Get／Put 回傳實際傳送的位元組數，不足即失敗）──
            const auto ole_stream=to_storage?call(0):call(extended?6:1);
            const auto ole_read=[&](std::size_t size)->Task<std::optional<std::vector<std::uint8_t>>>{
                if(size>data_limit)throw std::bad_alloc();std::vector<std::uint8_t> out;out.reserve(size);
                while(out.size()<size){
                    const auto piece=static_cast<std::uint32_t>(std::min(size-out.size(),chunk_size));
                    if(co_await service_callback::call(method(ole_stream,0),{ole_stream,chunk,piece})!=piece)co_return std::nullopt;
                    const auto at=out.size();out.resize(at+piece);m.read(GuestAddress{chunk},std::span<std::uint8_t>(out.data()+at,piece));
                }
                co_return out;};
            const auto ole_write=[&](const std::vector<std::uint8_t>& data)->Task<bool>{
                for(std::size_t at=0;at<data.size();){
                    const auto piece=static_cast<std::uint32_t>(std::min(data.size()-at,chunk_size));m.write(GuestAddress{chunk},std::span<const std::uint8_t>(data.data()+at,piece));
                    if(co_await service_callback::call(method(ole_stream,1),{ole_stream,chunk,piece})!=piece)co_return false;at+=piece;
                }
                co_return true;};
            // ── IStream ──
            const auto stream_write=[&](std::uint64_t stream,const std::vector<std::uint8_t>& data)->Task<std::uint32_t>{
                for(std::size_t at=0;at<data.size();){
                    const auto piece=static_cast<std::uint32_t>(std::min(data.size()-at,chunk_size));m.write(GuestAddress{chunk},std::span<const std::uint8_t>(data.data()+at,piece));
                    const auto written=cell(11);const auto hr=co_await com(stream,4,{chunk,piece,written});if(failed(hr))co_return hr;
                    if(m.load(GuestAddress{written},32)!=piece)co_return 0x80030070U;at+=piece; // STG_E_MEDIUMFULL
                }
                co_return 0U;};
            // 讀到要求的長度或串流結尾（limit 為上限）；exact 時不足即 STG_E_READFAULT。
            const auto stream_read=[&](std::uint64_t stream,std::size_t limit,bool exact)->Task<std::pair<std::uint32_t,std::vector<std::uint8_t>>>{
                std::vector<std::uint8_t> out;if(limit>data_limit)throw std::bad_alloc();
                while(out.size()<limit){
                    const auto piece=static_cast<std::uint32_t>(std::min(limit-out.size(),chunk_size));const auto got_at=cell(11);
                    const auto hr=co_await com(stream,3,{chunk,piece,got_at});if(failed(hr))co_return std::pair{hr,std::move(out)};
                    const auto got=static_cast<std::uint32_t>(std::min<std::uint64_t>(m.load(GuestAddress{got_at},32),piece));
                    const auto at=out.size();out.resize(at+got);m.read(GuestAddress{chunk},std::span<std::uint8_t>(out.data()+at,got));if(got<piece)break;
                }
                co_return std::pair{exact && out.size()!=limit?0x8003001eU:0U,std::move(out)};};
            // ── IStorage 子串流 ──
            const auto create_stream=[&](std::uint64_t storage,std::u16string_view stream_name,const std::vector<std::uint8_t>& data)->Task<std::uint32_t>{
                const auto out=cell(10);auto hr=co_await com(storage,3,{text(stream_name),0x1011,0,0,out}); // STGM_CREATE｜STGM_SHARE_EXCLUSIVE｜STGM_WRITE
                if(failed(hr))co_return hr;const auto stream=m.load(GuestAddress{out},width);hr=co_await stream_write(stream,data);(void)co_await release(stream);co_return hr;};
            const auto read_stream=[&](std::uint64_t storage,std::u16string_view stream_name)->Task<std::pair<std::uint32_t,std::vector<std::uint8_t>>>{
                const auto out=cell(10);const auto hr=co_await com(storage,4,{text(stream_name),0,0x10,0,out}); // STGM_READ｜STGM_SHARE_EXCLUSIVE
                if(failed(hr))co_return std::pair{hr,std::vector<std::uint8_t>{}};const auto stream=m.load(GuestAddress{out},width);
                auto read=co_await stream_read(stream,data_limit,false);(void)co_await release(stream);co_return read;};
            // HGLOBAL 串流的內容（目前位置為長度，例如 OleSaveToStream 之後）。
            const auto global_stream_bytes=[&](std::uint64_t stream)->Task<std::pair<std::uint32_t,std::vector<std::uint8_t>>>{
                std::vector<std::uint8_t> out;const auto position=cell(9);auto hr=co_await seek(stream,1,position);if(failed(hr))co_return std::pair{hr,std::move(out)};
                const auto size=m.load(GuestAddress{position},64);if(size>data_limit)throw std::bad_alloc();
                const auto global_at=cell(8);hr=co_await api("ole32.dll","GetHGlobalFromStream",{stream,global_at});if(failed(hr))co_return std::pair{hr,std::move(out)};
                const auto global=m.load(GuestAddress{global_at},width);const auto locked=co_await api_value("kernel32.dll","GlobalLock",{global});
                if(!locked)co_return std::pair{out_of_memory,std::move(out)};out.resize(static_cast<std::size_t>(size));m.read(GuestAddress{locked},std::span<std::uint8_t>(out));
                (void)co_await api("kernel32.dll","GlobalUnlock",{global});co_return std::pair{0U,std::move(out)};};
            const auto clipboard_name=[&](std::uint32_t format)->Task<std::u16string>{
                const auto buffer=temporary.allocate(2*256);if(!buffer)throw std::bad_alloc();
                const auto length=co_await api("user32.dll","GetClipboardFormatNameW",{format,buffer,256});
                co_return length?read_utf16(m,GuestAddress{buffer},256):std::u16string{};};
            const auto register_format=[&](std::u16string_view format_name)->Task<std::uint32_t>{
                co_return (co_await api("user32.dll","RegisterClipboardFormatW",{text(format_name)}))&0xffffU;};
            struct Presentation {bool present{};std::uint32_t format{};std::u16string format_name;std::int32_t cx{},cy{};std::vector<std::uint8_t> data;};

            if(to_storage){
                // (lpolestream, pstg, ptd)／(polestm, pstg, pcfFormat, plwWidth, plHeight, pdwSize, pmedium)
                const auto storage=call(1);if(!ole_stream || !storage)throw std::invalid_argument("OleConvert");
                const auto medium=extended?call(6):0;std::uint32_t medium_type=0;
                if(medium){medium_type=static_cast<std::uint32_t>(m.load(GuestAddress{medium},32));if(medium_type!=0 && medium_type!=4){call.return_to(s,dv_e_tymed);co_return std::nullopt;}}
                const auto dword=[&]()->Task<std::optional<std::uint32_t>>{auto data=co_await ole_read(4);if(!data)co_return std::nullopt;co_return get32(*data,0);};
                std::uint32_t failure=0;
                const auto lpas=[&]()->Task<std::optional<std::u16string>>{
                    const auto length=co_await dword();if(!length){failure=get_error;co_return std::nullopt;}if(!*length)co_return std::u16string{};
                    if(*length>65536){failure=stream_format;co_return std::nullopt;}auto data=co_await ole_read(*length);if(!data){failure=get_error;co_return std::nullopt;}
                    co_return ansi_text(*data);};
                // ObjectHeader
                const auto version=co_await dword();const auto format_id=version?co_await dword():std::nullopt;
                if(!format_id){result=get_error;}
                else if(*format_id!=1 && *format_id!=2){result=stream_format;}
                else{
                    const bool linked=*format_id==1;
                    auto class_name=co_await lpas();auto topic=class_name?co_await lpas():std::nullopt;auto item=topic?co_await lpas():std::nullopt;
                    std::optional<std::vector<std::uint8_t>> native;std::uint32_t update_option=0;
                    if(item){
                        if(linked){const auto network=co_await lpas();const auto reserved=network?co_await dword():std::nullopt;const auto option=reserved?co_await dword():std::nullopt;
                            if(!option){if(!failure)failure=get_error;}else update_option=*option;}
                        else{const auto size=co_await dword();if(!size)failure=get_error;else if(*size>data_limit)failure=out_of_memory;else{native=co_await ole_read(*size);if(!native)failure=get_error;}}
                    }
                    if(!item || failure){result=failure?failure:get_error;}
                    else if(class_name->empty()){result=stream_format;}
                    else{
                        // 展示物件
                        Presentation shown;
                        const auto p_version=co_await dword();const auto p_format=p_version?co_await dword():std::nullopt;
                        if(!p_format)failure=get_error;
                        else if(*p_format==5){
                            const auto p_class=co_await lpas();
                            if(p_class && (*p_class==u"METAFILEPICT" || *p_class==u"BITMAP" || *p_class==u"DIB")){
                                const auto cx=co_await dword();const auto cy=cx?co_await dword():std::nullopt;const auto size=cy?co_await dword():std::nullopt;
                                if(!size)failure=get_error;
                                else{
                                    shown.cx=static_cast<std::int32_t>(*cx);shown.cy=static_cast<std::int32_t>(*cy);if(shown.cy<0)shown.cy=-shown.cy;
                                    if(*p_class==u"METAFILEPICT"){
                                        // PresentationDataSize＝資料＋8（METAFILEPICT16）；8 表示沒有資料。
                                        if(*size<8)failure=stream_format;
                                        else if(auto header=co_await ole_read(8);!header)failure=get_error;
                                        else if(*size>8){auto bits=co_await ole_read(*size-8);if(!bits)failure=get_error;else{shown.present=true;shown.format=3;shown.data=std::move(*bits);}}
                                    }else if(*size){
                                        auto bits=co_await ole_read(*size);
                                        if(!bits)failure=get_error;
                                        else if(*p_class==u"DIB"){shown.present=true;shown.format=8;shown.data=std::move(*bits);}
                                        else{
                                            // Bitmap16（[MS-WMF] 2.2.2.1）：Type、Width、Height、WidthBytes（WORD）、Planes、BitsPixel（BYTE）、Bits；以 GDI 轉成 24 位元 DIB。
                                            const auto& b=*bits;bool converted=false;
                                            if(b.size()>=10){
                                                const auto word=[&](std::size_t at){return std::uint32_t{b[at]}|(std::uint32_t{b[at+1]}<<8);};
                                                const std::uint32_t w=word(2),h=word(4),row=word(6),planes=b[8],depth=b[9];
                                                const std::uint32_t stride=((w*planes*depth+15)/16)*2;
                                                if(w && h && planes==1 && (depth==1 || depth==4 || depth==8 || depth==16 || depth==24 || depth==32) && row>=(w*depth+7)/8 &&
                                                   std::uint64_t{row}*h<=b.size()-10 && std::uint64_t{stride}*h<=data_limit){
                                                    std::vector<std::uint8_t> packed(std::size_t{stride}*h,0);
                                                    for(std::uint32_t y=0;y<h;++y)std::copy_n(b.begin()+10+std::ptrdiff_t{row}*y,std::min(row,stride),packed.begin()+std::ptrdiff_t{stride}*y);
                                                    const auto source=temporary.allocate(packed.size());const std::uint32_t dib_stride=((w*24+31)/32)*4;
                                                    const auto pixels=temporary.allocate(std::size_t{dib_stride}*h),info=temporary.allocate(44);
                                                    if(!source || !pixels || !info)throw std::bad_alloc();
                                                    m.write(GuestAddress{source},packed);
                                                    const auto bitmap=co_await api_value("gdi32.dll","CreateBitmap",{w,h,planes,depth,source});
                                                    const auto dc=bitmap?co_await api_value("user32.dll","GetDC",{0}):0;
                                                    if(dc){
                                                        std::vector<std::uint8_t> header;put32(header,40);put32(header,w);put32(header,h);put16(header,1);put16(header,24);
                                                        put32(header,0);put32(header,dib_stride*h);put32(header,0);put32(header,0);put32(header,0);put32(header,0);
                                                        m.write(GuestAddress{info},header);
                                                        const auto lines=co_await api("gdi32.dll","GetDIBits",{dc,bitmap,0,h,pixels,info,0});
                                                        (void)co_await api("user32.dll","ReleaseDC",{0,dc});
                                                        if(lines==h){shown.data=std::move(header);shown.data.resize(40+std::size_t{dib_stride}*h);
                                                            m.read(GuestAddress{pixels},std::span<std::uint8_t>(shown.data.data()+40,std::size_t{dib_stride}*h));
                                                            shown.present=true;shown.format=8;converted=true;}
                                                    }
                                                    if(bitmap)(void)co_await api("gdi32.dll","DeleteObject",{bitmap});
                                                }
                                            }
                                            if(!converted)failure=bitmap_error;
                                        }
                                    }
                                }
                            }else if(p_class){
                                // 剪貼簿格式展示：標準格式值，或 0 後接已登錄格式名稱（StringFormatDataSize 為名稱長度含 NUL）。
                                const auto format=co_await dword();
                                if(!format)failure=get_error;
                                else{
                                    std::u16string format_name;std::uint32_t value=*format&0xffffU;
                                    if(!*format){
                                        const auto length=co_await dword();
                                        if(!length)failure=get_error;
                                        else if(!*length || *length>65536)failure=stream_format;
                                        else if(auto bytes=co_await ole_read(*length);!bytes)failure=get_error;
                                        else{
                                            // 若名稱本身又帶長度前置（StringFormatData 為完整 LengthPrefixedAnsiString），略過內層長度。
                                            if(bytes->size()>4 && get32(*bytes,0)==bytes->size()-4)bytes->erase(bytes->begin(),bytes->begin()+4);
                                            format_name=ansi_text(*bytes);if(format_name.empty())failure=stream_format;else value=co_await register_format(format_name);
                                        }
                                    }
                                    if(!failure){
                                        const auto size=co_await dword();
                                        if(!size)failure=get_error;
                                        else if(*size){auto bits=co_await ole_read(*size);if(!bits)failure=get_error;else{shown.present=value!=0;shown.format=value;shown.format_name=format_name;shown.data=std::move(*bits);}}
                                    }
                                }
                            }else if(!failure)failure=get_error;
                        }else if(*p_format!=0)failure=stream_format;
                        if(failure){result=failure;}
                        else if(native && native->size()>=compound_signature.size() && std::equal(compound_signature.begin(),compound_signature.end(),native->begin())){
                            // OLE 2 物件：原生資料是整個複合檔，開啟後複製到 pstg。
                            const auto global=co_await api_value("kernel32.dll","GlobalAlloc",{2,native->size()});if(!global)throw std::bad_alloc();
                            const auto locked=co_await api_value("kernel32.dll","GlobalLock",{global});
                            if(!locked){(void)co_await api_value("kernel32.dll","GlobalFree",{global});throw std::bad_alloc();}
                            m.write(GuestAddress{locked},*native);(void)co_await api("kernel32.dll","GlobalUnlock",{global});
                            const auto bytes_at=cell(0);result=co_await api("ole32.dll","CreateILockBytesOnHGlobal",{global,1,bytes_at});
                            if(failed(result))(void)co_await api_value("kernel32.dll","GlobalFree",{global});
                            else{
                                const auto lock_bytes=m.load(GuestAddress{bytes_at},width);const auto source_at=cell(1);
                                result=co_await api("ole32.dll","StgOpenStorageOnILockBytes",{lock_bytes,0,0x10,0,0,source_at}); // STGM_READ｜STGM_SHARE_EXCLUSIVE
                                if(!failed(result)){const auto source=m.load(GuestAddress{source_at},width);result=co_await com(source,7,{0,0,0,storage});(void)co_await release(source);}
                                else result=stream_format;
                                (void)co_await release(lock_bytes);
                            }
                            if(!failed(result))result=0;
                        }else{
                            // 類別：OLE 1 類別名稱即 ProgID；未登錄時 CLSID_NULL。
                            const auto clsid_at=temporary.allocate(16);if(!clsid_at)throw std::bad_alloc();m.fill(GuestAddress{clsid_at},0,16);
                            if(failed(co_await api("ole32.dll","CLSIDFromProgID",{text(*class_name),clsid_at})))m.fill(GuestAddress{clsid_at},0,16);
                            WindowsGuid clsid{};m.read(GuestAddress{clsid_at},clsid);
                            if(linked){const auto link_at=temporary.allocate(16);if(!link_at)throw std::bad_alloc();m.write(GuestAddress{link_at},std_ole_link);result=co_await api("ole32.dll","WriteClassStg",{storage,link_at});}
                            else result=co_await api("ole32.dll","WriteClassStg",{storage,clsid_at});
                            // CompObj：完整使用者類型（未登錄時用類別名稱），剪貼簿格式為以類別名稱登錄的格式。
                            if(!failed(result)){
                                std::u16string user=*class_name;const auto user_at=cell(2);
                                if(!failed(co_await api("ole32.dll","OleRegGetUserType",{clsid_at,1,user_at}))){
                                    if(const auto pointer=m.load(GuestAddress{user_at},width)){user=read_utf16(m,GuestAddress{pointer},32767);(void)co_await api("ole32.dll","CoTaskMemFree",{pointer});}}
                                const auto format=co_await register_format(*class_name);
                                result=co_await api("ole32.dll","WriteFmtUserTypeStg",{storage,format,text(user)});
                            }
                            // \1Ole：內嵌只有固定的 20 位元組；連結另寫絕對來源 moniker（file!item 組合的 OleSaveToStream 格式）、CLSID 與時間。
                            if(!failed(result)){
                                // OLE 1 的 oleupdate_oncall（2）對應 OLEUPDATE_ONCALL（3）；always／onsave／onclose 在 OLE 2 沒有對應值，視為 OLEUPDATE_ALWAYS（1）。
                                const std::uint32_t ole2_update=!linked?0U:update_option==2U?3U:1U;
                                std::vector<std::uint8_t> ole;put32(ole,0x02000001U);put32(ole,linked?1U:0U);put32(ole,ole2_update);put32(ole,0);put32(ole,0);
                                if(linked){
                                    std::vector<std::uint8_t> moniker_data;const auto file_at=cell(3);
                                    result=co_await api("ole32.dll","CreateFileMoniker",{text(*topic),file_at});
                                    std::uint64_t moniker=failed(result)?0:m.load(GuestAddress{file_at},width);
                                    if(moniker && !item->empty()){
                                        const auto item_at=cell(4),joined_at=cell(5);
                                        result=co_await api("ole32.dll","CreateItemMoniker",{text(u"!"),text(*item),item_at});
                                        if(failed(result)){(void)co_await release(moniker);moniker=0;} // 不可寫出少了項目名的連結
                                        else{const auto part=m.load(GuestAddress{item_at},width);result=co_await api("ole32.dll","CreateGenericComposite",{moniker,part,joined_at});(void)co_await release(part);
                                            (void)co_await release(moniker);moniker=failed(result)?0:m.load(GuestAddress{joined_at},width);}
                                    }
                                    if(moniker){
                                        const auto stream_at=cell(6);result=co_await api("ole32.dll","CreateStreamOnHGlobal",{0,1,stream_at});
                                        if(!failed(result)){const auto stream=m.load(GuestAddress{stream_at},width);result=co_await api("ole32.dll","OleSaveToStream",{moniker,stream});
                                            if(!failed(result)){auto saved=co_await global_stream_bytes(stream);result=saved.first;moniker_data=std::move(saved.second);}
                                            (void)co_await release(stream);}
                                        (void)co_await release(moniker);
                                    }
                                    if(!failed(result)){
                                        put32(ole,0);put32(ole,static_cast<std::uint32_t>(moniker_data.size()+4));ole.insert(ole.end(),moniker_data.begin(),moniker_data.end());
                                        put32(ole,0xffffffffU);ole.insert(ole.end(),clsid.begin(),clsid.end());put32(ole,0);put32(ole,0);ole.insert(ole.end(),24,0);
                                    }
                                }
                                if(!failed(result))result=co_await create_stream(storage,u"\x0001" u"Ole",ole);
                            }
                            if(!failed(result) && native){std::vector<std::uint8_t> data;put32(data,static_cast<std::uint32_t>(native->size()));data.insert(data.end(),native->begin(),native->end());
                                result=co_await create_stream(storage,u"\x0001" u"Ole10Native",data);}
                            if(!failed(result) && shown.present && !extended){
                                // \2OlePres000：剪貼簿格式、目標裝置（ptd）、DVASPECT_CONTENT、lindex -1、advf 0、保留、寬、高、大小、資料。
                                std::vector<std::uint8_t> pres;
                                if(shown.format<0xc000){put32(pres,0xffffffffU);put32(pres,shown.format);}
                                else{auto format_name=shown.format_name.empty()?co_await clipboard_name(shown.format):shown.format_name;put_text(pres,format_name);}
                                std::vector<std::uint8_t> device;
                                if(const auto ptd=call(2)){const auto size=static_cast<std::uint32_t>(m.load(GuestAddress{ptd},32));if(size<12 || size>65536)throw std::invalid_argument("OleConvert");
                                    device.resize(size);m.read(GuestAddress{ptd},std::span<std::uint8_t>(device));}
                                put32(pres,static_cast<std::uint32_t>(device.size()+4));pres.insert(pres.end(),device.begin(),device.end());
                                put32(pres,1);put32(pres,0xffffffffU);put32(pres,0);put32(pres,0);
                                put32(pres,static_cast<std::uint32_t>(shown.cx));put32(pres,static_cast<std::uint32_t>(shown.cy));put32(pres,static_cast<std::uint32_t>(shown.data.size()));
                                pres.insert(pres.end(),shown.data.begin(),shown.data.end());
                                result=co_await create_stream(storage,u"\x0002" u"OlePres000",pres);
                            }
                            if(!failed(result))result=shown.present || extended?0U:no_presentation;
                        }
                        if(extended && !failed(result)){
                            // Ex：展示資料改由參數傳回（沒有展示時格式 0）。
                            if(call(2))m.store(GuestAddress{call(2)},16,shown.present?shown.format:0U);
                            if(call(3))m.store(GuestAddress{call(3)},32,shown.present?static_cast<std::uint32_t>(shown.cx):0U);
                            if(call(4))m.store(GuestAddress{call(4)},32,shown.present?static_cast<std::uint32_t>(shown.cy):0U);
                            if(call(5))m.store(GuestAddress{call(5)},32,shown.present?static_cast<std::uint32_t>(shown.data.size()):0U);
                            if(shown.present && medium){
                                if(medium_type==4)result=co_await stream_write(m.load(GuestAddress{medium+unit},width),shown.data);
                                else{
                                    const auto global=co_await api_value("kernel32.dll","GlobalAlloc",{2,std::max<std::size_t>(shown.data.size(),1)});if(!global)throw std::bad_alloc();
                                    const auto locked=co_await api_value("kernel32.dll","GlobalLock",{global});
                                    if(!locked){(void)co_await api_value("kernel32.dll","GlobalFree",{global});throw std::bad_alloc();}
                                    m.write(GuestAddress{locked},shown.data);(void)co_await api("kernel32.dll","GlobalUnlock",{global});
                                    m.store(GuestAddress{medium},32,1);m.store(GuestAddress{medium+unit},width,global);m.store(GuestAddress{medium+2*unit},width,0); // TYMED_HGLOBAL
                                }
                            }
                        }
                    }
                }
            }else{
                // (pstg, lpolestream)／(pstg, cfFormat, lWidth, lHeight, dwSize, pmedium, polestm)
                const auto storage=call(0);if(!storage || !ole_stream)throw std::invalid_argument("OleConvert");
                const auto ex_format=extended?static_cast<std::uint32_t>(call(1))&0xffffU:0U;const auto medium=extended?call(5):0;
                if(ex_format){
                    // 呈現資料只接受 TYMED_HGLOBAL／TYMED_ISTREAM（DV_E_TYMED），hGlobal／pstm 不可為 NULL（DV_E_STGMEDIUM）；在任何巢狀呼叫前檢查。
                    if(!medium)throw std::invalid_argument("OleConvert");const auto type=static_cast<std::uint32_t>(m.load(GuestAddress{medium},32));
                    if(type!=1 && type!=4){call.return_to(s,dv_e_tymed);co_return std::nullopt;}
                    if(!handle(m.load(GuestAddress{medium+unit},width))){call.return_to(s,dv_e_stgmedium);co_return std::nullopt;}
                }
                const auto clsid_at=temporary.allocate(16);if(!clsid_at)throw std::bad_alloc();
                result=co_await api("ole32.dll","ReadClassStg",{storage,clsid_at});
                if(failed(result))result=storage_format;
                else{
                    // \1Ole：連結物件的旗標、更新選項、絕對來源 moniker 與物件 CLSID。
                    bool linked=false;std::uint32_t update_option=0;std::u16string topic,item;
                    auto [ole_status,ole]=co_await read_stream(storage,u"\x0001" u"Ole");
                    if(!failed(ole_status) && ole.size()>=20 && (get32(ole,4)&1U)){
                        linked=true;update_option=get32(ole,8)==3U?2U:0U;std::size_t at=16;bool bad=false; // OLEUPDATE_ONCALL→oleupdate_oncall，其餘→oleupdate_always
                        const auto field=[&]()->std::uint32_t{if(at+4>ole.size()){bad=true;return 0;}const auto value=get32(ole,at);at+=4;return value;};
                        const auto skip=[&](std::uint32_t size){if(!size)return;if(size<4 || size-4>ole.size()-at){bad=true;return;}at+=size-4;};
                        skip(field());if(!bad)skip(field());
                        std::vector<std::uint8_t> moniker_data;
                        if(!bad){const auto size=field();if(bad || size<4 || size-4>ole.size()-at)bad=true;else{moniker_data.assign(ole.begin()+static_cast<std::ptrdiff_t>(at),ole.begin()+static_cast<std::ptrdiff_t>(at+size-4));at+=size-4;}}
                        if(!bad && field()==0xffffffffU && !bad && at+16<=ole.size())m.write(GuestAddress{clsid_at},std::span<const std::uint8_t>(ole.data()+at,16));
                        if(bad || moniker_data.empty())result=storage_format;
                        else{
                            const auto stream_at=cell(0);result=co_await api("ole32.dll","CreateStreamOnHGlobal",{0,1,stream_at});
                            if(!failed(result)){
                                const auto stream=m.load(GuestAddress{stream_at},width);result=co_await stream_write(stream,moniker_data);
                                if(!failed(result))result=co_await seek(stream,0,0);
                                const auto iid_at=temporary.allocate(16),moniker_at=cell(1);if(!iid_at)throw std::bad_alloc();m.write(GuestAddress{iid_at},iid_moniker);
                                if(!failed(result))result=co_await api("ole32.dll","OleLoadFromStream",{stream,iid_at,moniker_at});
                                (void)co_await release(stream);
                                if(!failed(result)){
                                    const auto moniker=m.load(GuestAddress{moniker_at},width);const auto context_at=cell(2);
                                    result=co_await api("ole32.dll","CreateBindCtx",{0,context_at});
                                    if(!failed(result)){
                                        const auto context=m.load(GuestAddress{context_at},width);const auto display_at=cell(3);
                                        result=co_await com(moniker,20,{context,0,display_at});(void)co_await release(context);
                                        if(!failed(result)){
                                            if(const auto pointer=m.load(GuestAddress{display_at},width)){
                                                const auto display=read_utf16(m,GuestAddress{pointer},32767);(void)co_await api("ole32.dll","CoTaskMemFree",{pointer});
                                                const auto bang=display.find(u'!');topic=display.substr(0,bang);if(bang!=display.npos)item=display.substr(bang+1);}
                                            if(topic.empty())result=storage_format;
                                        }
                                    }
                                    (void)co_await release(moniker);
                                }
                            }
                            if(failed(result))result=storage_format;
                        }
                    }
                    // 類別名稱：ProgIDFromCLSID，否則 CompObj 的已登錄剪貼簿格式名稱。
                    std::u16string class_name;
                    if(!failed(result)){
                        const auto progid_at=cell(4);
                        if(!failed(co_await api("ole32.dll","ProgIDFromCLSID",{clsid_at,progid_at})))
                            if(const auto pointer=m.load(GuestAddress{progid_at},width)){class_name=read_utf16(m,GuestAddress{pointer},256);(void)co_await api("ole32.dll","CoTaskMemFree",{pointer});}
                        if(class_name.empty()){
                            const auto format_at=cell(5);
                            if(!failed(co_await api("ole32.dll","ReadFmtUserTypeStg",{storage,format_at,0}))){
                                const auto format=static_cast<std::uint32_t>(m.load(GuestAddress{format_at},16));if(format>=0xc000)class_name=co_await clipboard_name(format);}
                        }
                        if(class_name.empty())result=storage_format;
                    }
                    std::vector<std::uint8_t> out;
                    if(!failed(result)){
                        put32(out,0x00000501U);put32(out,linked?1U:2U);put_text(out,class_name);
                        if(linked){put_text(out,topic);put_text(out,item);put32(out,0);put32(out,0);put32(out,update_option);} // NetworkName 空字串、Reserved
                        else{
                            put32(out,0);put32(out,0); // TopicName、ItemName 空字串
                            std::vector<std::uint8_t> native;
                            auto [native_status,raw]=co_await read_stream(storage,u"\x0001" u"Ole10Native");
                            if(!failed(native_status)){
                                if(raw.size()<4 || get32(raw,0)>raw.size()-4)result=storage_format;else native.assign(raw.begin()+4,raw.begin()+4+get32(raw,0));
                            }else if(native_status!=file_not_found)result=native_status;
                            else{
                                // OLE 2 物件：整個儲存序列化成複合檔當原生資料。
                                const auto bytes_at=cell(6);result=co_await api("ole32.dll","CreateILockBytesOnHGlobal",{0,1,bytes_at});
                                if(!failed(result)){
                                    const auto lock_bytes=m.load(GuestAddress{bytes_at},width);const auto document_at=cell(7);
                                    result=co_await api("ole32.dll","StgCreateDocfileOnILockBytes",{lock_bytes,0x1012,0,document_at}); // CREATE｜READWRITE｜SHARE_EXCLUSIVE
                                    if(!failed(result)){
                                        const auto document=m.load(GuestAddress{document_at},width);result=co_await com(storage,7,{0,0,0,document}); // IStorage::CopyTo
                                        if(!failed(result))result=co_await com(document,9,{0}); // Commit(STGC_DEFAULT)
                                        (void)co_await release(document);
                                    }
                                    if(!failed(result)){
                                        m.fill(GuestAddress{stat},0,96);result=co_await com(lock_bytes,9,{stat,1}); // ILockBytes::Stat(STATFLAG_NONAME)
                                        const auto size=m.load(GuestAddress{stat+(x86_?8U:16U)},64);if(size>data_limit)throw std::bad_alloc();
                                        const auto global_at=cell(8);if(!failed(result))result=co_await api("ole32.dll","GetHGlobalFromILockBytes",{lock_bytes,global_at});
                                        if(!failed(result)){
                                            const auto global=m.load(GuestAddress{global_at},width);const auto locked=co_await api_value("kernel32.dll","GlobalLock",{global});
                                            if(!locked)result=out_of_memory;else{native.resize(static_cast<std::size_t>(size));m.read(GuestAddress{locked},std::span<std::uint8_t>(native));(void)co_await api("kernel32.dll","GlobalUnlock",{global});}
                                        }
                                    }
                                    (void)co_await release(lock_bytes);
                                }
                            }
                            if(!failed(result)){put32(out,static_cast<std::uint32_t>(native.size()));out.insert(out.end(),native.begin(),native.end());}
                        }
                    }
                    if(!failed(result)){
                        Presentation shown;
                        if(extended){
                            if(ex_format){
                                // Ex：展示來自參數（HGLOBAL 或 IStream 中的序列化資料，dwSize 位元組）。
                                const auto type=static_cast<std::uint32_t>(m.load(GuestAddress{medium},32));const auto source=m.load(GuestAddress{medium+unit},width);
                                const auto size=static_cast<std::uint32_t>(call(4));shown.present=true;shown.format=ex_format;
                                shown.cx=static_cast<std::int32_t>(static_cast<std::uint32_t>(call(2)));shown.cy=static_cast<std::int32_t>(static_cast<std::uint32_t>(call(3)));
                                if(size>data_limit)throw std::bad_alloc();
                                if(type==4){auto [hr,data]=co_await stream_read(source,size,true);if(failed(hr))result=hr;else shown.data=std::move(data);}
                                else{
                                    // 先配置再鎖定：配置失敗不會留下呼叫端 HGLOBAL 的鎖定計數。
                                    shown.data.resize(size);
                                    const auto available=co_await api_value("kernel32.dll","GlobalSize",{source});const auto locked=available>=size?co_await api_value("kernel32.dll","GlobalLock",{source}):0;
                                    if(!locked)result=dv_e_stgmedium;else{m.read(GuestAddress{locked},std::span<std::uint8_t>(shown.data));(void)co_await api("kernel32.dll","GlobalUnlock",{source});}
                                }
                            }
                        }else{
                            auto [pres_status,pres]=co_await read_stream(storage,u"\x0002" u"OlePres000");
                            if(!failed(pres_status) && pres.size()>=4){
                                std::size_t at=0;bool bad=false;
                                const auto field=[&]()->std::uint32_t{if(at+4>pres.size()){bad=true;return 0;}const auto value=get32(pres,at);at+=4;return value;};
                                const auto marker=field();
                                if(marker==0xffffffffU || marker==0xfffffffeU)shown.format=field()&0xffffU;
                                else if(marker){if(marker>256 || marker>pres.size()-at)bad=true;else{shown.format_name=ansi_text(std::vector<std::uint8_t>(pres.begin()+static_cast<std::ptrdiff_t>(at),pres.begin()+static_cast<std::ptrdiff_t>(at+marker)));at+=marker;
                                    if(shown.format_name.empty())bad=true;else shown.format=co_await register_format(shown.format_name);}}
                                if(marker && !bad){
                                    const auto device=field();if(device<4 || device-4>pres.size()-std::min(at,pres.size()))bad=true;else at+=device-4;
                                    (void)field();(void)field();(void)field();(void)field(); // Aspect、lindex、advf、保留
                                    shown.cx=static_cast<std::int32_t>(field());shown.cy=static_cast<std::int32_t>(field());const auto size=field();
                                    if(!bad && size<=pres.size()-at && shown.format){shown.present=true;shown.data.assign(pres.begin()+static_cast<std::ptrdiff_t>(at),pres.begin()+static_cast<std::ptrdiff_t>(at+size));}
                                }
                            }
                            // 小畫家物件的原生資料就是 DIB，Windows 不附展示。
                            std::u16string upper_class=class_name;for(auto& c:upper_class)c=unicode_case_unit(c,true);
                            if(upper_class==u"PBRUSH")shown.present=false;
                        }
                        if(!failed(result)){
                            put32(out,0x00000501U);
                            if(!shown.present)put32(out,0);
                            else if(shown.format==3 || shown.format==8 || shown.format==2){
                                put32(out,5);put_text(out,shown.format==3?u"METAFILEPICT":shown.format==8?u"DIB":u"BITMAP");
                                put32(out,static_cast<std::uint32_t>(shown.cx));put32(out,static_cast<std::uint32_t>(-shown.cy));
                                if(shown.format==3){
                                    // METAFILEPICT16：MM_ANISOTROPIC、寬、高（HIMETRIC）、hMF 0。
                                    put32(out,static_cast<std::uint32_t>(shown.data.size()+8));put16(out,8);put16(out,static_cast<std::uint16_t>(shown.cx));put16(out,static_cast<std::uint16_t>(shown.cy));put16(out,0);
                                }else put32(out,static_cast<std::uint32_t>(shown.data.size()));
                                out.insert(out.end(),shown.data.begin(),shown.data.end());
                            }else{
                                put32(out,5);put_text(out,class_name);
                                if(shown.format<0xc000)put32(out,shown.format);
                                else{const auto format_name=shown.format_name.empty()?co_await clipboard_name(shown.format):shown.format_name;
                                    if(format_name.empty())result=storage_format;else{put32(out,0);put_text(out,format_name);}}
                                put32(out,static_cast<std::uint32_t>(shown.data.size()));out.insert(out.end(),shown.data.begin(),shown.data.end());
                            }
                        }
                        if(!failed(result))result=co_await ole_write(out)?0U:put_error;
                    }
                }
            }
        }catch(const std::bad_alloc&){result=out_of_memory;}
        catch(const std::invalid_argument&){result=invalid_arg;}
        catch(const MemoryFault&){result=invalid_arg;}
        call.return_to(s,result);co_return std::nullopt;
    });
}
