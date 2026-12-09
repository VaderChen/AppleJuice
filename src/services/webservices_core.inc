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
        return finish(invalid_operation);
    }catch(const MemoryFault&){return finish(invalid_argument);}
}
