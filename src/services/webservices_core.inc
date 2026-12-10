// webservices.dll（WWSAPI）的核心物件：錯誤物件、堆積、日期時間與 XML 字串比較。包含於 invoke_compatibility 開頭。
// 物件 handle 是一小塊客體記憶體的位址，內容由宿主端的表保存；堆積配置與錯誤字串都放在客體堆積，重設或釋放時一併歸還。
// 尚未提供：XML 讀寫器、訊息、通道、接聽器、服務代理（其餘 128 個入口）。
if(service.family=="webservices.dll"){
    struct WsError{std::vector<std::pair<std::uint64_t,std::uint32_t>> strings;std::uint32_t code{};std::uint16_t language{};};
    struct WsHeap{std::uint64_t maximum{},trim{},used{};std::vector<std::uint64_t> blocks;};
    struct WsState{std::map<std::uint64_t,WsError> errors;std::map<std::uint64_t,WsHeap> heaps;};
    static std::mutex ws_guard;static std::map<const WindowsServices*,WsState> ws_states;
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    const auto d=[&](unsigned index){return static_cast<std::uint32_t>(arg(index));};
    constexpr std::uint32_t invalid_argument=0x80070057U,out_of_memory=0x8007000eU,invalid_format=0x803d0000U,invalid_operation=0x803d0003U,quota_exceeded=0x803d0008U;
    const std::lock_guard lock(ws_guard);auto& ws=ws_states[this];
    const auto release_strings=[&](WsError& error){for(const auto& [address,length]:error.strings){(void)length;(void)free_heap(memory,address,state);}error.strings.clear();};
    const auto release_blocks=[&](WsHeap& heap){for(const auto block:heap.blocks)(void)free_heap(memory,block,state);heap.blocks.clear();heap.used=0;};
    try{
        if(symbol=="WsCreateError"){
            // (WS_ERROR_PROPERTY*｛id, value, valueSize｝, count, WS_ERROR**)：建立時只能指定 WS_ERROR_PROPERTY_LANGID（2）。
            if(!arg(2) || (d(1) && !arg(0)))return finish(invalid_argument);memory.check(GuestAddress{arg(2)},unit,Access::Write);
            WsError created;created.language=0x0409;const unsigned stride=x86_?12U:24U;
            for(std::uint32_t i=0;i<d(1);++i){
                const auto at=arg(0)+std::uint64_t{i}*stride;const auto id=memory.load(GuestAddress{at},32),value=memory.load(GuestAddress{at+unit},bits),size=memory.load(GuestAddress{at+2*unit},32);
                if(id!=2 || !value || size!=2)return finish(invalid_argument);created.language=static_cast<std::uint16_t>(memory.load(GuestAddress{value},16));
            }
            const auto handle=allocate_heap(memory,16);if(!handle)return finish(out_of_memory);
            ws.errors.emplace(handle,std::move(created));memory.store(GuestAddress{arg(2)},bits,handle);return finish(0);
        }
        if(symbol=="WsFreeError" || symbol=="WsResetError" || symbol=="WsAddErrorString" || symbol=="WsGetErrorString" || symbol=="WsGetErrorProperty" || symbol=="WsSetErrorProperty"){
            const auto found=ws.errors.find(arg(0));
            if(symbol=="WsFreeError"){if(found!=ws.errors.end()){release_strings(found->second);ws.errors.erase(found);(void)free_heap(memory,arg(0),state);}return finish(0);} // void
            if(found==ws.errors.end())return finish(invalid_argument);auto& error=found->second;
            if(symbol=="WsResetError"){release_strings(error);error.code=0;return finish(0);}
            if(symbol=="WsAddErrorString"){
                // (error, const WS_STRING*｛length, chars｝)：複製字串；最新加入的排在索引 0。
                if(!arg(1))return finish(invalid_argument);const auto length=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(1)},32));const auto chars=memory.load(GuestAddress{arg(1)+unit},bits);
                if((length && !chars) || length>(1U<<20))return finish(invalid_argument);
                std::vector<std::uint8_t> bytes(std::size_t{length}*2);if(length)memory.read(GuestAddress{chars},bytes);
                const auto copy=allocate_heap(memory,std::max<std::size_t>(bytes.size(),2));if(!copy)return finish(out_of_memory);
                if(!bytes.empty())memory.write(GuestAddress{copy},bytes);error.strings.emplace_back(copy,length);return finish(0);
            }
            if(symbol=="WsGetErrorString"){
                // (error, index, WS_STRING* out)：指標在錯誤物件重設或釋放前有效。
                if(!arg(2) || d(1)>=error.strings.size())return finish(invalid_argument);
                const auto& [address,length]=error.strings[error.strings.size()-1-d(1)];
                memory.store(GuestAddress{arg(2)},32,length);memory.store(GuestAddress{arg(2)+unit},bits,address);return finish(0);
            }
            // WsGetErrorProperty／WsSetErrorProperty(error, id, buffer, bufferSize)：STRING_COUNT 0（ULONG，唯讀）、ORIGINAL_ERROR_CODE 1（ULONG）、LANGID 2（LANGID）。
            const auto id=d(1),size=d(3);if(!arg(2) || id>2 || size!=(id==2?2U:4U))return finish(invalid_argument);
            if(symbol=="WsGetErrorProperty"){
                if(id==2)memory.store(GuestAddress{arg(2)},16,error.language);
                else memory.store(GuestAddress{arg(2)},32,id==0?static_cast<std::uint32_t>(error.strings.size()):error.code);
                return finish(0);
            }
            if(id==0)return finish(invalid_argument);
            if(id==1)error.code=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(2)},32));else error.language=static_cast<std::uint16_t>(memory.load(GuestAddress{arg(2)},16));
            return finish(0);
        }
        if(symbol=="WsDecodeUrl" || symbol=="WsEncodeUrl"){
            // WS_STRING｛ULONG length; WCHAR* chars｝；WS_HTTP_URL 等五種 URL 結構配置相同：｛scheme; WS_STRING host; USHORT port; WS_STRING portAsString, path, query, fragment｝。
            // WsDecodeUrl(const WS_STRING* url, flags, heap, WS_URL** out, error)、WsEncodeUrl(const WS_URL* url, flags, heap, WS_STRING* out, error)。
            // 限制：跳脫規則為一般 URI 規則的近似（路徑、查詢、片段中的保留字元與非 ASCII 以 UTF-8 的 %XX 表示），未與實機逐字比對。
            const unsigned string_size=2*unit,host_at=unit,port_at=host_at+string_size,first_at=port_at+unit,url_size=first_at+4*string_size;
            static constexpr std::array<std::pair<std::u16string_view,std::uint16_t>,5> schemes{{{u"http",80},{u"https",443},{u"net.tcp",808},{u"soap.udp",3702},{u"net.pipe",0}}};
            const auto heap_found=ws.heaps.find(arg(2));if(!arg(0) || !arg(3) || d(1) || heap_found==ws.heaps.end())return finish(invalid_argument);auto& heap=heap_found->second;
            const auto reserve=[&](std::uint64_t size)->std::uint64_t{
                if(size>heap.maximum || heap.used>heap.maximum-size)return 0;const auto block=allocate_heap(memory,std::max<std::size_t>(static_cast<std::size_t>(size),1));
                if(block){heap.blocks.push_back(block);heap.used+=size;}return block;};
            const auto read_string=[&](std::uint64_t at){const auto length=memory.load(GuestAddress{at},32);const auto chars=memory.load(GuestAddress{at+unit},bits);
                std::u16string value;if(length>65536)return value;for(std::uint64_t i=0;i<length && chars;++i)value.push_back(static_cast<char16_t>(memory.load(GuestAddress{chars+i*2},16)));return value;};
            if(symbol=="WsDecodeUrl"){
                memory.check(GuestAddress{arg(3)},unit,Access::Write);const auto url=read_string(arg(0));
                const auto separator=url.find(u"://");if(separator==url.npos)return finish(invalid_format);
                auto scheme_name=url.substr(0,separator);for(auto& c:scheme_name)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c+32);
                const auto scheme=std::find_if(schemes.begin(),schemes.end(),[&](const auto& item){return item.first==scheme_name;});if(scheme==schemes.end())return finish(invalid_format);
                std::size_t at=separator+3;std::u16string host,port_text;
                if(at<url.size() && url[at]==u'['){const auto close=url.find(u']',at);if(close==url.npos)return finish(invalid_format);host=url.substr(at,close-at+1);at=close+1;}
                else{const auto end=url.find_first_of(u":/?#",at);host=url.substr(at,end==url.npos?url.npos:end-at);at=end==url.npos?url.size():end;}
                if(host.empty())return finish(invalid_format);
                std::uint32_t port=scheme->second;
                if(at<url.size() && url[at]==u':'){
                    const auto end=url.find_first_of(u"/?#",++at);port_text=url.substr(at,end==url.npos?url.npos:end-at);at=end==url.npos?url.size():end;
                    if(port_text.empty() || port_text.size()>5)return finish(invalid_format);port=0;
                    for(const auto c:port_text){if(c<u'0' || c>u'9')return finish(invalid_format);port=port*10+static_cast<std::uint32_t>(c-u'0');}
                    if(port>65535)return finish(invalid_format);
                }
                const auto part=[&](std::u16string_view stops){const auto end=url.find_first_of(stops,at);auto value=url.substr(at,end==url.npos?url.npos:end-at);at=end==url.npos?url.size():end;return value;};
                const auto unescape=[&](const std::u16string& value,bool& valid){
                    if(value.find(u'%')==value.npos)return value;std::string bytes;const auto hex=[](char16_t c){return c>=u'0' && c<=u'9'?c-u'0':c>=u'a' && c<=u'f'?c-u'a'+10:c>=u'A' && c<=u'F'?c-u'A'+10:-1;};
                    const auto narrow=utf16_to_utf8(value);
                    for(std::size_t i=0;i<narrow.size();++i){
                        if(narrow[i]!='%'){bytes.push_back(narrow[i]);continue;}
                        if(i+2>=narrow.size() || hex(static_cast<char16_t>(narrow[i+1]))<0 || hex(static_cast<char16_t>(narrow[i+2]))<0){valid=false;return value;}
                        bytes.push_back(static_cast<char>(hex(static_cast<char16_t>(narrow[i+1]))*16+hex(static_cast<char16_t>(narrow[i+2]))));i+=2;
                    }
                    return utf8_to_utf16_lossy(bytes);};
                bool valid=true;const auto path=unescape(part(u"?#"),valid);std::u16string query,fragment;
                if(at<url.size() && url[at]==u'?'){++at;query=unescape(part(u"#"),valid);}
                if(at<url.size() && url[at]==u'#'){++at;fragment=unescape(url.substr(at),valid);}
                if(!valid)return finish(invalid_format);
                const std::array<const std::u16string*,5> texts{&host,&port_text,&path,&query,&fragment};std::uint64_t total=url_size;for(const auto* text:texts)total+=text->size()*2;
                const auto block=reserve(total);if(!block)return finish(total>heap.maximum || heap.used>heap.maximum-total?quota_exceeded:out_of_memory);
                memory.fill(GuestAddress{block},0,url_size);memory.store(GuestAddress{block},32,static_cast<std::uint32_t>(scheme-schemes.begin()));memory.store(GuestAddress{block+port_at},16,port);
                std::uint64_t cursor=block+url_size;const std::array<unsigned,5> offsets{host_at,first_at,first_at+string_size,first_at+2*string_size,first_at+3*string_size};
                for(std::size_t i=0;i<texts.size();++i){
                    memory.store(GuestAddress{block+offsets[i]},32,texts[i]->size());if(texts[i]->empty())continue;
                    memory.store(GuestAddress{block+offsets[i]+unit},bits,cursor);for(const auto c:*texts[i]){memory.store(GuestAddress{cursor},16,c);cursor+=2;}
                }
                memory.store(GuestAddress{arg(3)},bits,block);return finish(0);
            }
            const auto scheme_index=memory.load(GuestAddress{arg(0)},32);if(scheme_index>=schemes.size())return finish(invalid_argument);
            memory.check(GuestAddress{arg(3)},string_size,Access::Write);
            const auto host=read_string(arg(0)+host_at),port_text=read_string(arg(0)+first_at),path=read_string(arg(0)+first_at+string_size),
                query=read_string(arg(0)+first_at+2*string_size),fragment=read_string(arg(0)+first_at+3*string_size);
            const auto port=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(0)+port_at},16));if(host.empty())return finish(invalid_format);
            const auto escape=[&](const std::u16string& value,std::string_view keep){
                std::u16string out;static constexpr char digits[]="0123456789ABCDEF";
                for(const auto byte:utf16_to_utf8(value)){
                    const auto c=static_cast<unsigned char>(byte);
                    const bool plain=(c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') || std::string_view("-._~!$&'()*+,;=:@").find(static_cast<char>(c))!=std::string_view::npos || keep.find(static_cast<char>(c))!=keep.npos;
                    if(plain)out.push_back(static_cast<char16_t>(c));else{out.push_back(u'%');out.push_back(static_cast<char16_t>(digits[c>>4]));out.push_back(static_cast<char16_t>(digits[c&15]));}
                }
                return out;};
            std::u16string url(schemes[scheme_index].first);url+=u"://";url+=host;
            if(!port_text.empty()){url.push_back(u':');url+=port_text;}
            else if(port!=schemes[scheme_index].second){url.push_back(u':');url+=utf8_to_utf16_lossy(std::to_string(port));}
            url+=escape(path,"/");if(!query.empty()){url.push_back(u'?');url+=escape(query,"/?");}if(!fragment.empty()){url.push_back(u'#');url+=escape(fragment,"/?");}
            const auto block=reserve(url.size()*2);if(!block)return finish(url.size()*2>heap.maximum || heap.used>heap.maximum-url.size()*2?quota_exceeded:out_of_memory);
            std::uint64_t cursor=block;for(const auto c:url){memory.store(GuestAddress{cursor},16,c);cursor+=2;}
            memory.store(GuestAddress{arg(3)},32,url.size());memory.store(GuestAddress{arg(3)+unit},bits,block);return finish(0);
        }
        if(symbol=="WsCreateHeap"){
            // (SIZE_T maxSize, SIZE_T trimSize, properties＝NULL, propertyCount＝0, WS_HEAP**, WS_ERROR*)
            if(!arg(4) || arg(2) || d(3))return finish(invalid_argument);memory.check(GuestAddress{arg(4)},unit,Access::Write);
            const auto handle=allocate_heap(memory,16);if(!handle)return finish(out_of_memory);
            const auto mask=x86_?0xffffffffULL:~0ULL;ws.heaps.emplace(handle,WsHeap{arg(0)&mask,arg(1)&mask,0,{}});memory.store(GuestAddress{arg(4)},bits,handle);return finish(0);
        }
        if(symbol=="WsFreeHeap" || symbol=="WsResetHeap" || symbol=="WsAlloc" || symbol=="WsGetHeapProperty"){
            const auto found=ws.heaps.find(arg(0));
            if(symbol=="WsFreeHeap"){if(found!=ws.heaps.end()){release_blocks(found->second);ws.heaps.erase(found);(void)free_heap(memory,arg(0),state);}return finish(0);} // void
            if(found==ws.heaps.end())return finish(invalid_argument);auto& heap=found->second;
            if(symbol=="WsResetHeap"){release_blocks(heap);return finish(0);}
            if(symbol=="WsAlloc"){
                // (heap, SIZE_T size, void** ptr, error)：累計配置超過 maxSize 回 WS_E_QUOTA_EXCEEDED；個別區塊不能單獨釋放。
                if(!arg(2))return finish(invalid_argument);memory.check(GuestAddress{arg(2)},unit,Access::Write);
                const auto size=arg(1)&(x86_?0xffffffffULL:~0ULL);
                if(size>heap.maximum || heap.used>heap.maximum-size)return finish(quota_exceeded);
                const auto block=allocate_heap(memory,std::max<std::size_t>(static_cast<std::size_t>(size),1));if(!block)return finish(out_of_memory);
                heap.blocks.push_back(block);heap.used+=size;memory.store(GuestAddress{arg(2)},bits,block);return finish(0);
            }
            // WsGetHeapProperty(heap, id, buffer, bufferSize, error)：MAX_SIZE 0、TRIM_SIZE 1、REQUESTED_SIZE 2、ACTUAL_SIZE 3，都是 SIZE_T。
            if(!arg(2) || d(1)>3 || d(3)!=unit)return finish(invalid_argument);
            memory.store(GuestAddress{arg(2)},bits,d(1)==0?heap.maximum:d(1)==1?heap.trim:heap.used);return finish(0);
        }
        if(symbol=="WsDateTimeToFileTime" || symbol=="WsFileTimeToDateTime"){
            // WS_DATETIME｛ULONGLONG ticks（自西元 1 年 1 月 1 日起的 100 奈秒數）; format｝與 FILETIME（自 1601 年起）互轉。
            constexpr std::uint64_t epoch=504911232000000000ULL,latest=3155378975999999999ULL;
            if(!arg(0) || !arg(1))return finish(invalid_argument);
            if(symbol=="WsDateTimeToFileTime"){
                const auto ticks=memory.load(GuestAddress{arg(0)},64);if(ticks<epoch || ticks>latest)return finish(invalid_format);
                memory.store(GuestAddress{arg(1)},64,ticks-epoch);return finish(0);
            }
            const auto filetime=memory.load(GuestAddress{arg(0)},64);if(filetime>latest-epoch)return finish(invalid_format);
            memory.store(GuestAddress{arg(1)},64,filetime+epoch);memory.store(GuestAddress{arg(1)+8},32,0);return finish(0); // WS_DATETIME_FORMAT_UTC
        }
        if(symbol=="WsXmlStringEquals"){
            // (const WS_XML_STRING* a｛length, bytes, dictionary, id｝, b, error)：位元組完全相同回 S_OK，否則 S_FALSE。
            if(!arg(0) || !arg(1))return finish(invalid_argument);
            const auto length=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(0)},32));if(length!=memory.load(GuestAddress{arg(1)},32))return finish(1);
            if(length>(1U<<24))return finish(invalid_argument);
            std::vector<std::uint8_t> left(length),right(length);
            if(length){memory.read(GuestAddress{memory.load(GuestAddress{arg(0)+unit},bits)},left);memory.read(GuestAddress{memory.load(GuestAddress{arg(1)+unit},bits)},right);}
            return finish(left==right?0U:1U);
        }
        // XML 寫入器（文字編碼、UTF-8、輸出到寫入器自己的緩衝區）。
        // 限制：不支援二進位／MTOM 編碼、串流輸出、WS_XML_BUFFER 輸出與位置操作；字典字串只取其位元組；
        // 文字型別支援 UTF8、UTF16、BASE64、BOOL、INT32、INT64、UINT64。
        if(symbol=="WsCreateWriter" || symbol=="WsFreeWriter" || symbol=="WsSetOutput" || symbol=="WsFlushWriter" || symbol=="WsGetWriterProperty" || symbol.starts_with("WsWriteStart") ||
           symbol.starts_with("WsWriteEnd") || symbol=="WsWriteXmlnsAttribute" || symbol=="WsWriteText" || symbol=="WsWriteChars" || symbol=="WsWriteCharsUtf8" || symbol=="WsWriteBytes" || symbol=="WsWriteQualifiedName"){
            struct WsElement{std::string name;std::vector<std::pair<std::string,std::string>> bindings;};
            struct WsWriter{std::string out;std::vector<WsElement> open;std::string carry;bool start_open{},in_attribute{},in_cdata{},declaration{},ready{};char quote{'"'};std::uint64_t block{};std::uint32_t generated{};};
            static std::map<const WindowsServices*,std::map<std::uint64_t,WsWriter>> ws_writers; // 由 ws_guard 保護
            auto& writers=ws_writers[this];constexpr std::uint32_t not_implemented=0x80004001U;const unsigned stride=x86_?12U:24U;
            if(symbol=="WsCreateWriter"){
                // (WS_XML_WRITER_PROPERTY*｛id, value, valueSize｝, count, WS_XML_WRITER**, error)：建立時只採用 WRITE_DECLARATION（3）。
                if(!arg(2) || (d(1) && !arg(0)) || d(1)>64)return finish(invalid_argument);memory.check(GuestAddress{arg(2)},unit,Access::Write);
                WsWriter created;
                for(std::uint32_t i=0;i<d(1);++i){
                    const auto at=arg(0)+std::uint64_t{i}*stride;const auto id=memory.load(GuestAddress{at},32),value=memory.load(GuestAddress{at+unit},bits),size=memory.load(GuestAddress{at+2*unit},32);
                    if(id==3){if(!value || size!=4)return finish(invalid_argument);created.declaration=memory.load(GuestAddress{value},32)!=0;}
                }
                const auto handle=allocate_heap(memory,16);if(!handle)return finish(out_of_memory);
                writers.emplace(handle,std::move(created));memory.store(GuestAddress{arg(2)},bits,handle);return finish(0);
            }
            const auto found=writers.find(arg(0));
            if(symbol=="WsFreeWriter"){if(found!=writers.end()){if(found->second.block)(void)free_heap(memory,found->second.block,state);writers.erase(found);(void)free_heap(memory,arg(0),state);}return finish(0);} // void
            if(found==writers.end())return finish(invalid_argument);auto& writer=found->second;
            if(symbol=="WsSetOutput"){
                // (writer, WS_XML_WRITER_ENCODING*｛type｝, WS_XML_WRITER_OUTPUT*｛type｝, properties, count, error)：NULL 表示文字 UTF-8 與緩衝區輸出。
                if(arg(1)){
                    if(memory.load(GuestAddress{arg(1)},32)!=1)return finish(not_implemented); // WS_XML_WRITER_ENCODING_TYPE_TEXT
                    if(const auto charset=memory.load(GuestAddress{arg(1)+4},32);charset>1)return finish(not_implemented); // WS_CHARSET_AUTO／UTF8
                }
                if(arg(2) && memory.load(GuestAddress{arg(2)},32)!=1)return finish(not_implemented); // WS_XML_WRITER_OUTPUT_TYPE_BUFFER
                const bool declaration=writer.declaration;const auto block=writer.block;writer=WsWriter{};writer.declaration=declaration;writer.block=block;writer.ready=true;
                if(declaration)writer.out="<?xml version=\"1.0\" encoding=\"utf-8\"?>";
                return finish(0);
            }
            if(!writer.ready)return finish(invalid_operation);
            const auto xml_string=[&](std::uint64_t at)->std::optional<std::string>{
                if(!at)return std::nullopt;const auto length=static_cast<std::uint32_t>(memory.load(GuestAddress{at},32));const auto bytes=memory.load(GuestAddress{at+unit},bits);
                if(length>(1U<<20) || (length && !bytes))memory.check(GuestAddress{0},1,Access::Read); // 無效的字串描述：以存取錯誤結束（外層轉成 E_INVALIDARG）
                if(length>(1U<<20) || (length && !bytes))return std::nullopt;
                std::string value(length,'\0');if(length)memory.read(GuestAddress{bytes},std::span(reinterpret_cast<std::uint8_t*>(value.data()),length));return value;};
            const auto escape=[&](std::string_view text,bool attribute,char quote){
                std::string result;result.reserve(text.size());
                for(const char ch:text){
                    if(ch=='&')result+="&amp;";else if(ch=='<')result+="&lt;";else if(ch=='>' && !attribute)result+="&gt;";
                    else if(attribute && ch==quote)result+=quote=='"'?"&quot;":"&apos;";else result.push_back(ch);
                }
                return result;};
            const auto close_start=[&]{if(writer.start_open){writer.out.push_back('>');writer.start_open=false;}};
            const auto base64=[&](std::string_view bytes){
                static constexpr char digits[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";std::string result;
                for(std::size_t i=0;i<bytes.size();i+=3){
                    const auto left=bytes.size()-i;const std::uint32_t group=(std::uint32_t{static_cast<std::uint8_t>(bytes[i])}<<16)|(left>1?std::uint32_t{static_cast<std::uint8_t>(bytes[i+1])}<<8:0U)|(left>2?std::uint32_t{static_cast<std::uint8_t>(bytes[i+2])}:0U);
                    result.push_back(digits[(group>>18)&63]);result.push_back(digits[(group>>12)&63]);result.push_back(left>1?digits[(group>>6)&63]:'=');result.push_back(left>2?digits[group&63]:'=');
                }
                return result;};
            // 連續的 WsWriteBytes 形成同一段 base64；不足三個位元組的尾端留到下一次，其他寫入前補齊。
            const auto settle=[&]{if(!writer.carry.empty()){if(!writer.in_attribute)close_start();writer.out+=base64(writer.carry);writer.carry.clear();}};
            const auto resolve=[&](std::string_view prefix)->std::optional<std::string>{
                for(auto element=writer.open.rbegin();element!=writer.open.rend();++element)for(auto binding=element->bindings.rbegin();binding!=element->bindings.rend();++binding)if(binding->first==prefix)return binding->second;
                if(prefix=="xml")return std::string("http://www.w3.org/XML/1998/namespace");return std::nullopt;};
            const auto find_prefix=[&](std::string_view ns,bool allow_default)->std::optional<std::string>{
                for(auto element=writer.open.rbegin();element!=writer.open.rend();++element)for(auto binding=element->bindings.rbegin();binding!=element->bindings.rend();++binding)
                    if(binding->second==ns && (allow_default || !binding->first.empty()) && resolve(binding->first)==std::optional<std::string>(std::string(ns)))return binding->first;
                return std::nullopt;};
            const auto declare=[&](const std::string& prefix,const std::string& ns,char quote){
                writer.out+=" xmlns";if(!prefix.empty()){writer.out.push_back(':');writer.out+=prefix;}
                writer.out.push_back('=');writer.out.push_back(quote);writer.out+=escape(ns,true,quote);writer.out.push_back(quote);writer.open.back().bindings.emplace_back(prefix,ns);};
            const auto write_text=[&](std::string_view text){
                settle();if(writer.in_attribute){writer.out+=escape(text,true,writer.quote);return;}
                close_start();if(writer.in_cdata)writer.out+=text;else writer.out+=escape(text,false,'"');};
            if(symbol=="WsWriteStartElement"){
                // (writer, WS_XML_STRING* prefix, localName, ns, error)：prefix 為 NULL 時沿用範圍內已繫結的前置字元，沒有就用預設命名空間。
                if(writer.in_attribute || writer.in_cdata)return finish(invalid_operation);const auto local=xml_string(arg(2));const auto ns=xml_string(arg(3));if(!local || local->empty() || !ns)return finish(invalid_argument);
                auto prefix=xml_string(arg(1));if(!prefix)prefix=ns->empty()?std::string{}:find_prefix(*ns,true).value_or(std::string{});
                if(!prefix->empty() && ns->empty())return finish(invalid_argument);
                if(writer.open.size()>=4096)return finish(quota_exceeded);
                settle();close_start();writer.open.push_back({prefix->empty()?*local:*prefix+":"+*local,{}});writer.out.push_back('<');writer.out+=writer.open.back().name;writer.start_open=true;
                const auto current=resolve(*prefix);if(current?*current!=*ns:!ns->empty())declare(*prefix,*ns,'"');
                return finish(0);
            }
            if(symbol=="WsWriteEndStartElement"){if(!writer.start_open || writer.in_attribute)return finish(invalid_operation);close_start();return finish(0);}
            if(symbol=="WsWriteEndElement"){
                if(writer.open.empty() || writer.in_attribute || writer.in_cdata)return finish(invalid_operation);settle();
                if(writer.start_open){writer.out+="/>";writer.start_open=false;}else{writer.out+="</";writer.out+=writer.open.back().name;writer.out.push_back('>');}
                writer.open.pop_back();return finish(0);
            }
            if(symbol=="WsWriteXmlnsAttribute"){
                // (writer, prefix, ns, BOOL singleQuote, error)
                if(!writer.start_open || writer.in_attribute)return finish(invalid_operation);const auto ns=xml_string(arg(2));if(!ns)return finish(invalid_argument);
                const auto prefix=xml_string(arg(1)).value_or(std::string{});
                for(const auto& binding:writer.open.back().bindings)if(binding.first==prefix)return finish(binding.second==*ns?0U:invalid_operation);
                declare(prefix,*ns,d(3)?'\'':'"');return finish(0);
            }
            if(symbol=="WsWriteStartAttribute"){
                // (writer, prefix, localName, ns, BOOL singleQuote, error)：屬性不能使用預設命名空間，需要時產生前置字元。
                if(!writer.start_open || writer.in_attribute)return finish(invalid_operation);const auto local=xml_string(arg(2));const auto ns=xml_string(arg(3));if(!local || local->empty() || !ns)return finish(invalid_argument);
                const char quote=d(4)?'\'':'"';auto prefix=xml_string(arg(1));
                if(!prefix){
                    if(ns->empty())prefix=std::string{};
                    else if(auto bound=find_prefix(*ns,false))prefix=std::move(bound);
                    else{do prefix="p"+std::to_string(++writer.generated);while(resolve(*prefix));}
                }
                if(prefix->empty()!=ns->empty())return finish(invalid_argument);
                if(!prefix->empty()){const auto current=resolve(*prefix);if(!current)declare(*prefix,*ns,quote);else if(*current!=*ns)return finish(invalid_operation);}
                writer.out.push_back(' ');if(!prefix->empty()){writer.out+=*prefix;writer.out.push_back(':');}writer.out+=*local;writer.out.push_back('=');writer.out.push_back(quote);
                writer.in_attribute=true;writer.quote=quote;return finish(0);
            }
            if(symbol=="WsWriteEndAttribute"){if(!writer.in_attribute)return finish(invalid_operation);settle();writer.out.push_back(writer.quote);writer.in_attribute=false;return finish(0);}
            if(symbol=="WsWriteStartCData"){if(writer.in_attribute || writer.in_cdata || writer.open.empty())return finish(invalid_operation);settle();close_start();writer.out+="<![CDATA[";writer.in_cdata=true;return finish(0);}
            if(symbol=="WsWriteEndCData"){if(!writer.in_cdata)return finish(invalid_operation);writer.out+="]]>";writer.in_cdata=false;return finish(0);}
            if(symbol=="WsWriteChars" || symbol=="WsWriteCharsUtf8" || symbol=="WsWriteBytes"){
                // (writer, 資料, 數量, error)：WsWriteChars 的數量是 UTF-16 字元數，其餘是位元組數。
                const auto count=d(2);if(count>(1U<<24) || (count && !arg(1)))return finish(invalid_argument);
                if(!writer.in_attribute && writer.open.empty())return finish(invalid_operation);
                std::vector<std::uint8_t> data(std::size_t{count}*(symbol=="WsWriteChars"?2U:1U));if(!data.empty())memory.read(GuestAddress{arg(1)},data);
                if(symbol=="WsWriteBytes"){
                    if(!writer.in_attribute)close_start();writer.carry.append(reinterpret_cast<const char*>(data.data()),data.size());
                    const auto whole=writer.carry.size()/3*3;writer.out+=base64(std::string_view(writer.carry).substr(0,whole));writer.carry.erase(0,whole);return finish(0);
                }
                if(symbol=="WsWriteChars"){std::u16string text(count,u'\0');for(std::uint32_t i=0;i<count;++i)text[i]=static_cast<char16_t>(data[i*2]|(data[i*2+1]<<8));write_text(utf16_to_utf8(text));}
                else write_text(std::string_view(reinterpret_cast<const char*>(data.data()),data.size()));
                return finish(0);
            }
            if(symbol=="WsWriteText"){
                // (writer, WS_XML_TEXT*｛textType, …｝, error)
                if(!arg(1))return finish(invalid_argument);if(!writer.in_attribute && writer.open.empty())return finish(invalid_operation);
                const auto type=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(1)},32));
                if(type==1){const auto value=xml_string(arg(1)+unit);if(!value)return finish(invalid_argument);write_text(*value);return finish(0);}
                if(type==2 || type==3){
                    const auto bytes=memory.load(GuestAddress{arg(1)+unit},bits);const auto count=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(1)+2*unit},32));
                    if(count>(1U<<24) || (count && !bytes) || (type==2 && (count&1U)))return finish(invalid_argument);
                    std::vector<std::uint8_t> data(count);if(count)memory.read(GuestAddress{bytes},data);
                    if(type==3){settle();if(!writer.in_attribute)close_start();writer.out+=base64(std::string_view(reinterpret_cast<const char*>(data.data()),data.size()));return finish(0);}
                    std::u16string text(count/2,u'\0');for(std::uint32_t i=0;i<count/2;++i)text[i]=static_cast<char16_t>(data[i*2]|(data[i*2+1]<<8));
                    write_text(utf16_to_utf8(text));return finish(0);
                }
                if(type==4){write_text(memory.load(GuestAddress{arg(1)+4},32)?"true":"false");return finish(0);}
                if(type==5){write_text(std::to_string(static_cast<std::int32_t>(memory.load(GuestAddress{arg(1)+4},32))));return finish(0);}
                if(type==6){write_text(std::to_string(static_cast<std::int64_t>(memory.load(GuestAddress{arg(1)+8},64))));return finish(0);}
                if(type==7){write_text(std::to_string(memory.load(GuestAddress{arg(1)+8},64)));return finish(0);}
                return finish(not_implemented);
            }
            if(symbol=="WsWriteQualifiedName"){
                // (writer, prefix, localName, ns, error)：寫入「前置字元:名稱」文字；prefix 為 NULL 時依命名空間找已繫結的前置字元。
                const auto local=xml_string(arg(2));if(!local || local->empty())return finish(invalid_argument);if(!writer.in_attribute && writer.open.empty())return finish(invalid_operation);
                auto prefix=xml_string(arg(1));
                if(!prefix){const auto ns=xml_string(arg(3));if(!ns)return finish(invalid_argument);if(ns->empty())prefix=std::string{};else if(auto bound=find_prefix(*ns,true))prefix=std::move(bound);else return finish(invalid_format);}
                write_text(prefix->empty()?*local:*prefix+":"+*local);return finish(0);
            }
            if(symbol=="WsFlushWriter")return finish(0); // (writer, minSize, asyncContext, error)：緩衝區輸出沒有待送出的資料
            // WsGetWriterProperty(writer, id, value, valueSize, error)：CHARSET 6、BYTES 9（WS_BYTES｛length, bytes｝）、IN_ATTRIBUTE 10、BYTES_WRITTEN 15。
            const auto id=d(1),size=d(3);if(!arg(2))return finish(invalid_argument);
            if(id==6 || id==10 || id==15){if(size!=4)return finish(invalid_argument);settle();memory.store(GuestAddress{arg(2)},32,id==6?1U:id==10?(writer.in_attribute?1U:0U):static_cast<std::uint32_t>(writer.out.size()));return finish(0);}
            if(id!=9)return finish(invalid_argument);
            if(size!=2*unit)return finish(invalid_argument);settle();
            const auto block=allocate_heap(memory,std::max<std::size_t>(writer.out.size(),1));if(!block)return finish(out_of_memory);
            if(!writer.out.empty())memory.write(GuestAddress{block},std::span(reinterpret_cast<const std::uint8_t*>(writer.out.data()),writer.out.size()));
            if(writer.block)(void)free_heap(memory,writer.block,state);writer.block=block;
            memory.store(GuestAddress{arg(2)},32,writer.out.size());memory.store(GuestAddress{arg(2)+unit},bits,block);return finish(0);
        }
        return finish(invalid_operation);
    }catch(const MemoryFault&){return finish(invalid_argument);}
}
