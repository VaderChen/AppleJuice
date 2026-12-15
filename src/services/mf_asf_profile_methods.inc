else if(name.starts_with("CI_")){
    // IMFASFContentInfo：result_object 是目前的設定檔（SetProfile 指定或 ParseHeader 建立）。
    require(item->kind==mf::AsfContentInfo,no_interface);auto& asf=asf_state(*item);
    const auto buffer_of=[&](std::uint64_t p){require(p!=0,pointer_error);auto buffer=object(p,mf::Buffer);map_buffer(*buffer,true,false);return buffer;};
    if(name=="CI_GetHeaderSize"){
        // 開頭至少要有 MFASF_MIN_HEADER_BYTES（GUID＋QWORD）；回報 Header Object 與 Data Object 開頭（50 位元組）合計。
        check(arg(2),8);const auto buffer=buffer_of(arg(1));require(buffer->length>=24U,small);
        const auto head=data(buffer->data,24);
        require(std::equal(mf::asf_detail::header_object.begin(),mf::asf_detail::header_object.end(),head.begin()),asf_invalid_data_status);
        std::uint64_t size=0;for(unsigned n=0;n<8;++n)size|=std::uint64_t{head[16+n]}<<(8*n);
        require(size>=30 && size<=asf_header_limit,asf_invalid_data_status);put(arg(2),size+50U,64);
    }else if(name=="CI_ParseHeader"){
        const auto buffer=buffer_of(arg(1));const auto bytes=data(buffer->data,buffer->length);
        result=asf_parse_header(*item,bytes,arg(2));
    }else if(name=="CI_GenerateHeader"){
        // 緩衝區為 NULL 時只回報所需大小；不足時回報大小與 MF_E_BUFFERTOOSMALL。
        check(arg(2),4);const auto header=asf_generate_header(*item);put(arg(2),header.size());
        if(arg(1)){
            auto buffer=object(arg(1),mf::Buffer);require(buffer->maximum>=header.size(),small);
            map_buffer(*buffer,true,true);memory.write(GuestAddress{buffer->data},header);buffer->length=static_cast<std::uint32_t>(header.size());flush_buffer(*buffer,true);
        }
    }else if(name=="CI_GetProfile"){
        out(arg(1));require(item->result_object!=0,not_initialized);hold(item->result_object);put(arg(1),item->result_object,bits);
    }else if(name=="CI_SetProfile"){
        // 改用指定的設定檔：先前解析的標頭與檔案屬性不再適用（File ID 保留給下次產生的標頭）。
        require(arg(1)!=0,pointer_error);(void)object(arg(1),mf::AsfProfile);hold(arg(1));release(item->result_object);item->result_object=arg(1);
        asf.parsed.reset();asf.parsed_bytes.clear();asf.header.clear();asf.filled.clear();asf.header_size=asf.filled_count=0;asf.data_length.reset();
        asf.final_header.clear();
    }else if(name=="CI_GeneratePresentationDescriptor"){
        out(arg(1));require(item->result_object!=0,not_initialized);
        put(arg(1),asf_presentation(*object(item->result_object,mf::AsfProfile),&asf),bits);
    }else if(name=="CI_GetEncodingConfigurationPropertyStore"){
        // 串流 0 是檔案層級。每個串流的存放區只建立一次，之後傳回同一個（客體 IPropertyStore，內容資訊銷毀時放開）。
        out(arg(2));const auto number=static_cast<std::uint16_t>(d(1)&0xffffU);require(number<=127,asf_invalid_stream);
        // 先解析客體常式再配置存放格：內嵌映像缺少此匯出時回報 E_NOTIMPL，不留下空的存放格。
        std::uint64_t target=0;
        try{target=resolve("internal-propsys-memstore","GuestMFCachedPropertyStore").value;}catch(const std::invalid_argument&){throw Failure{0x80004001U};}
        require(target!=0,0x80004001U);
        auto cell=asf.stores.find(number);
        if(cell==asf.stores.end()){const auto p=allocate(unit);memory.fill(GuestAddress{p},0,unit);cell=asf.stores.emplace(number,p).first;}
        start_callbacks(state,memory,{{target,{cell->second,arg(2)}}},Continuation::ReturnCallback);
        return std::nullopt;
    }
}else if(name.starts_with("PF_")){
    // IMFASFProfile：GetStream／GetMutualExclusion 傳回內部物件；SetStream／AddMutualExclusion 存放複本。
    require(item->kind==mf::AsfProfile,no_interface);
    const auto find_stream=[&](std::uint32_t number){
        std::size_t n=0;while(n<item->children.size() && object(item->children[n],mf::AsfStreamConfig)->identifier!=number)++n;return n;};
    if(name=="PF_GetStreamCount"){check(arg(1),4);put(arg(1),item->children.size());}
    else if(name=="PF_GetStream"){
        require(d(1)<item->children.size(),invalid_index);const auto p=item->children[d(1)];
        if(arg(2))put(arg(2),object(p,mf::AsfStreamConfig)->identifier,16);
        if(arg(3)){check(arg(3),unit);hold(p);put(arg(3),p,bits);}
    }else if(name=="PF_GetStreamByNumber"){
        out(arg(2));const auto n=find_stream(d(1)&0xffffU);require(n<item->children.size(),asf_invalid_stream);
        hold(item->children[n]);put(arg(2),item->children[n],bits);
    }else if(name=="PF_SetStream"){
        require(arg(1)!=0,pointer_error);const auto from=object(arg(1),mf::AsfStreamConfig);
        require(from->identifier>=1 && from->identifier<=127,asf_invalid_stream);
        const auto copy=asf_clone_stream(*from);const auto n=find_stream(from->identifier);
        if(n<item->children.size()){release(item->children[n]);item->children[n]=copy;}else item->children.push_back(copy);
    }else if(name=="PF_RemoveStream"){
        const auto n=find_stream(d(1)&0xffffU);require(n<item->children.size(),asf_invalid_stream);
        const auto p=item->children[n];item->children.erase(item->children.begin()+static_cast<std::ptrdiff_t>(n));release(p);
    }else if(name=="PF_CreateStream"){
        // 建立的串流設定不加入設定檔（要以 SetStream 加入）；串流編號尚未指定。
        out(arg(2));require(arg(1)!=0,pointer_error);(void)object(arg(1),mf::MediaType);
        const auto p=make(mf::AsfStreamConfig);asf_guard(p,[&]{object(p,mf::AsfStreamConfig)->current_type=copy_media_type(arg(1));});put(arg(2),p,bits);
    }else if(name=="PF_GetMutualExclusionCount"){check(arg(1),4);put(arg(1),item->media_streams.size());}
    else if(name=="PF_GetMutualExclusion"){
        out(arg(2));require(d(1)<item->media_streams.size(),invalid_index);hold(item->media_streams[d(1)]);put(arg(2),item->media_streams[d(1)],bits);
    }else if(name=="PF_AddMutualExclusion"){
        require(arg(1)!=0,pointer_error);item->media_streams.push_back(asf_clone_mutex(*object(arg(1),mf::AsfMutex)));
    }else if(name=="PF_RemoveMutualExclusion"){
        require(d(1)<item->media_streams.size(),invalid_index);const auto p=item->media_streams[d(1)];
        item->media_streams.erase(item->media_streams.begin()+d(1));release(p);
    }else if(name=="PF_CreateMutualExclusion"){out(arg(1));put(arg(1),make(mf::AsfMutex),bits);}
    else if(name=="PF_GetStreamPrioritization" || name=="PF_CreateStreamPrioritization"){
        // IMFASFStreamPrioritization 沒有實作（與 Windows 相同）。
        if(arg(1))put(arg(1),0,bits);throw Failure{asf_not_implemented};
    }else if(name=="PF_AddStreamPrioritization" || name=="PF_RemoveStreamPrioritization")throw Failure{asf_not_implemented};
    else if(name=="PF_Clone"){out(arg(1));put(arg(1),asf_clone_profile(*item),bits);}
}else if(name.starts_with("ST_")){
    // IMFASFStreamConfig：媒體型別存複本，GetMediaType 傳回該複本。
    require(item->kind==mf::AsfStreamConfig,no_interface);
    const auto extensions=[&]()->std::vector<wm::DataUnitExtension>&{return asf_state(*item).extensions;};
    if(name=="ST_GetStreamType"){
        check(arg(1),16);require(item->current_type!=0,not_initialized);
        memory.write(GuestAddress{arg(1)},get(*object(item->current_type,mf::MediaType),mf::MF_MT_MAJOR_TYPE,72).id);
    }else if(name=="ST_GetStreamNumber")result=item->identifier&0xffffU;
    else if(name=="ST_SetStreamNumber"){const auto number=d(1)&0xffffU;require(number>=1 && number<=127,asf_invalid_stream);item->identifier=number;}
    else if(name=="ST_GetMediaType"){out(arg(1));require(item->current_type!=0,not_initialized);hold(item->current_type);put(arg(1),item->current_type,bits);}
    else if(name=="ST_SetMediaType"){
        require(arg(1)!=0,pointer_error);(void)object(arg(1),mf::MediaType);const auto copy=copy_media_type(arg(1));
        release(item->current_type);item->current_type=copy;
    }else if(name=="ST_GetPayloadExtensionCount"){check(arg(1),2);put(arg(1),extensions().size(),16);}
    else if(name=="ST_GetPayloadExtension"){
        // (wPayloadExtensionNumber, pguidExtensionSystemID, pcbExtensionDataSize, pbExtensionSystemInfo, pcbExtensionSystemInfo)：
        // 資訊緩衝區為 NULL 時只回報大小；不足時回報大小與 MF_E_BUFFERTOOSMALL。
        const auto& list=extensions();const auto index=d(1)&0xffffU;require(index<list.size(),invalid_index);const auto& e=list[index];
        require(arg(5)!=0 || arg(4)==0,pointer_error);
        if(arg(2)){check(arg(2),16);memory.write(GuestAddress{arg(2)},e.system);}
        if(arg(3))put(arg(3),e.size,16);
        if(arg(5)){
            check(arg(5),4);const auto capacity=memory.load(GuestAddress{arg(5)},32);put(arg(5),e.info.size());
            if(arg(4)){require(capacity>=e.info.size(),small);if(!e.info.empty()){check(arg(4),e.info.size());memory.write(GuestAddress{arg(4)},e.info);}}
        }
    }else if(name=="ST_AddPayloadExtension"){
        // GUID 以值傳遞（arg(1) 是複本的位址）；cbExtensionDataSize 為 0xffff 表示可變長度。
        const auto size=d(4);require(size==0 || arg(3)!=0,pointer_error);require(size<=1024U*1024U && extensions().size()<0xffff);
        wm::DataUnitExtension e;e.system=guid(arg(1));e.size=static_cast<std::uint16_t>(d(2)&0xffffU);e.info=data(arg(3),size);
        extensions().push_back(std::move(e));
    }else if(name=="ST_RemoveAllPayloadExtensions")extensions().clear();
    else if(name=="ST_Clone"){out(arg(1));put(arg(1),asf_clone_stream(*item),bits);}
}else if(name.starts_with("MX_")){
    // IMFASFMutualExclusion：每筆記錄是一組串流編號；不同記錄互斥。
    require(item->kind==mf::AsfMutex,no_interface);auto& records=asf_state(*item).records;
    const auto record=[&](std::uint32_t index)->std::vector<std::uint16_t>&{require(index<records.size(),invalid_index);return records[index];};
    if(name=="MX_GetType"){check(arg(1),16);memory.write(GuestAddress{arg(1)},item->extended);}
    else if(name=="MX_SetType")item->extended=guid(arg(1));
    else if(name=="MX_GetRecordCount"){check(arg(1),4);put(arg(1),records.size());}
    else if(name=="MX_GetStreamsForRecord"){
        // (dwRecordNumber, pwStreamNumArray, pcStreams)：陣列為 NULL 時只回報數量；不足時回報數量與 MF_E_BUFFERTOOSMALL。
        const auto& r=record(d(1));check(arg(3),4);const auto capacity=memory.load(GuestAddress{arg(3)},32);put(arg(3),r.size());
        if(arg(2)){require(capacity>=r.size(),small);if(!r.empty())check(arg(2),r.size()*2);for(std::size_t n=0;n<r.size();++n)put(arg(2)+n*2,r[n],16);}
    }else if(name=="MX_AddStreamForRecord"){
        auto& r=record(d(1));const auto number=static_cast<std::uint16_t>(d(2)&0xffffU);require(number>=1 && number<=127,asf_invalid_stream);
        require(std::find(r.begin(),r.end(),number)==r.end(),asf_invalid_request);r.push_back(number);
    }else if(name=="MX_RemoveStreamFromRecord"){
        auto& r=record(d(1));const auto found=std::find(r.begin(),r.end(),static_cast<std::uint16_t>(d(2)&0xffffU));
        require(found!=r.end(),asf_invalid_request);r.erase(found);
    }else if(name=="MX_RemoveRecord"){(void)record(d(1));records.erase(records.begin()+d(1));}
    else if(name=="MX_AddRecord"){check(arg(1),4);require(records.size()<0xffff);records.emplace_back();put(arg(1),records.size()-1);}
    else if(name=="MX_Clone"){out(arg(1));put(arg(1),asf_clone_mutex(*item),bits);}
}else if(name.starts_with("SP_")){
    // IMFASFSplitter：預設不選取任何串流；ParseData 以檔案的固定封包大小切出封包交給解多工（與 ASF 媒體來源共用 mf::AsfDemux），
    // 不足一個封包的資料留待下次。樣本時間為呈現時間（送出時間減 Preroll），關鍵畫格標記 MFSampleExtension_CleanPoint。
    // 不支援反向分割（MFASF_SPLITTER_REVERSE 回報 MF_E_INVALIDREQUEST）。
    require(item->kind==mf::AsfSplitter,no_interface);auto& asf=asf_state(*item);
    const auto movie=[&]{require(asf.movie!=nullptr,not_initialized);return asf.movie;};
    if(name=="SP_Initialize"){
        require(arg(1)!=0,invalid);auto described=asf_split_movie(*object(arg(1),mf::AsfContentInfo));
        asf.movie=std::move(described);asf.demux.reset(0);asf.demux.selected.reset();asf.pending.clear();asf.flags=asf.send_time=0;
    }else if(name=="SP_SetFlags"){(void)movie();require(!(d(1)&~3U),invalid);require(!(d(1)&1U),asf_invalid_request);asf.flags=d(1);}
    else if(name=="SP_GetFlags"){require(arg(1)!=0,invalid);put(arg(1),asf.flags);}
    else if(name=="SP_SelectStreams"){
        // 取代先前的選擇；數量為 0 表示全部不選。
        const auto described=movie();const auto count=d(2)&0xffffU;require(count==0 || arg(1)!=0,invalid);
        const auto numbers=data(arg(1),count*2U);std::bitset<128> chosen;
        for(std::uint32_t n=0;n<count;++n){
            const auto number=static_cast<std::uint32_t>(numbers[n*2]|numbers[n*2+1]<<8);
            require(number<128 && described->find(static_cast<std::uint8_t>(number))!=nullptr,asf_invalid_stream);chosen.set(number);
        }
        for(unsigned n=0;n<128;++n)if(asf.demux.selected.test(n)!=chosen.test(n))asf.demux.select(static_cast<std::uint8_t>(n),chosen.test(n));
    }else if(name=="SP_GetSelectedStreams"){
        // 數量是輸入輸出參數：不足時回報實際數量與 MF_E_BUFFERTOOSMALL。
        require(arg(2)!=0,invalid);const auto capacity=memory.load(GuestAddress{arg(2)},16);
        std::vector<std::uint16_t> list;for(std::uint16_t n=0;n<128;++n)if(asf.demux.selected.test(n))list.push_back(n);
        put(arg(2),list.size(),16);require(capacity>=list.size(),small);require(list.empty() || arg(1)!=0,invalid);
        if(!list.empty())check(arg(1),list.size()*2);for(std::size_t n=0;n<list.size();++n)put(arg(1)+n*2,list[n],16);
    }else if(name=="SP_ParseData"){
        // (pIBuffer, cbBufferOffset, cbLength)：長度 0 表示到緩衝區結尾；還有樣本沒取出時回報 MF_E_NOTACCEPTING。
        require(arg(1)!=0,invalid);const auto described=movie();auto buffer=object(arg(1),mf::Buffer);map_buffer(*buffer,true,false);
        const auto length=static_cast<std::uint32_t>(std::uint64_t{buffer->length}),offset=d(2);require(offset<=length,invalid);
        const auto count=d(3)?d(3):length-offset;require(count<=length-offset,invalid);
        require(asf.demux.ready.empty(),0xc00d36b5U);
        const auto bytes=data(buffer->data+offset,count);asf.pending.insert(asf.pending.end(),bytes.begin(),bytes.end());
        const std::size_t size=described->packet_size;std::size_t at=0;bool damaged=false;
        while(asf.pending.size()-at>=size){
            const std::span<const std::uint8_t> packet(asf.pending.data()+at,size);at+=size;
            try{asf.send_time=mf::asf_detail::packet_header(packet,size).send_time;asf.demux.feed(*described,packet);}
            catch(const std::exception&){damaged=true;}
        }
        asf.pending.erase(asf.pending.begin(),asf.pending.begin()+static_cast<std::ptrdiff_t>(at));
        require(!damaged,asf_invalid_data_status);
    }else if(name=="SP_GetNextSample"){
        // 沒有完整樣本時成功並傳回 NULL；還有樣本時狀態為 ASF_STATUSFLAGS_INCOMPLETE。
        require(arg(1)!=0 && arg(3)!=0,invalid);(void)movie();out(arg(3));put(arg(1),0);if(arg(2))put(arg(2),0,16);
        if(!asf.demux.ready.empty()){
            // 樣本建立成功後才把媒體物件移出佇列：配置失敗時客體重試仍取得同一個物件。
            const auto& media=asf.demux.ready.front();
            const auto p=bytes_sample(media.bytes,std::bit_cast<std::uint64_t>(media.time),std::nullopt);
            asf_guard(p,[&]{if(media.key)set(*object(p,mf::Sample),mf::MFSampleExtension_CleanPoint,value32(1));});
            const auto number=media.stream;asf.demux.ready.pop_front();
            put(arg(3),p,bits);if(arg(2))put(arg(2),number,16);put(arg(1),asf.demux.ready.empty()?0U:1U);
        }
    }else if(name=="SP_Flush"){asf.demux.partial.clear();asf.demux.ready.clear();asf.pending.clear();}
    else if(name=="SP_GetLastSendTime"){require(arg(1)!=0,invalid);put(arg(1),asf.send_time);}
}else if(name.starts_with("SL_")){
    // IMFASFStreamSelector：建立時取設定檔的快照（互斥為複本）；輸出與頻寬階段見 asf_selector_create。
    require(item->kind==mf::AsfSelector,no_interface);auto& asf=asf_state(*item);
    const auto output=[&](std::uint32_t n){require(n<asf.outputs.size(),asf_invalid_request);return static_cast<std::size_t>(n);};
    if(name=="SL_GetStreamCount"){check(arg(1),4);put(arg(1),asf.streams.size());}
    else if(name=="SL_GetOutputCount"){check(arg(1),4);put(arg(1),asf.outputs.size());}
    else if(name=="SL_GetOutputStreamCount"){const auto o=output(d(1));check(arg(2),4);put(arg(2),asf.outputs[o].size());}
    else if(name=="SL_GetOutputStreamNumbers"){
        // 陣列由呼叫端依 GetOutputStreamCount 配置。
        const auto o=output(d(1));const auto& list=asf.outputs[o];check(arg(2),std::max<std::size_t>(list.size(),1)*2);
        for(std::size_t n=0;n<list.size();++n)put(arg(2)+n*2,list[n],16);
    }else if(name=="SL_GetOutputFromStream"){
        check(arg(2),4);const auto number=static_cast<std::uint16_t>(d(1)&0xffffU);std::size_t found=asf.outputs.size();
        for(std::size_t o=0;o<asf.outputs.size() && found==asf.outputs.size();++o)
            if(std::find(asf.outputs[o].begin(),asf.outputs[o].end(),number)!=asf.outputs[o].end())found=o;
        require(found<asf.outputs.size(),asf_invalid_request);put(arg(2),found);
    }else if(name=="SL_GetOutputOverride"){const auto o=output(d(1));check(arg(2),4);put(arg(2),asf.overrides[o]);}
    else if(name=="SL_SetOutputOverride"){const auto o=output(d(1));require(d(2)<=2,invalid);asf.overrides[o]=d(2);}
    else if(name=="SL_GetOutputMutexCount"){const auto o=output(d(1));check(arg(2),4);put(arg(2),asf.output_mutexes[o].size());}
    else if(name=="SL_GetOutputMutex"){
        out(arg(3));const auto o=output(d(1));require(d(2)<asf.output_mutexes[o].size(),invalid);
        const auto mutex=item->media_streams[asf.output_mutexes[o][d(2)]];hold(mutex);put(arg(3),mutex,bits);
    }else if(name=="SL_SetOutputMutexSelection"){
        // 輸出屬於多個互斥時，每個互斥都要選一筆記錄。
        const auto o=output(d(1));require(d(2)<asf.output_mutexes[o].size(),invalid);const auto m=asf.output_mutexes[o][d(2)];
        const auto mutex=object(item->media_streams[m],mf::AsfMutex);const auto record=d(3)&0xffffU;
        require(mutex->asf && record<mutex->asf->records.size(),invalid);asf.chosen[{o,m}]=static_cast<std::uint16_t>(record);
    }else if(name=="SL_GetBandwidthStepCount"){check(arg(1),4);put(arg(1),asf.steps.size());}
    else if(name=="SL_GetBandwidthStep"){
        // (dwStepNum, pdwBitrate, rgwStreamNumbers, rgSelections)：兩個陣列由呼叫端依 GetStreamCount 配置。
        require(d(1)<asf.steps.size(),invalid);const auto& step=asf.steps[d(1)];
        if(arg(2))put(arg(2),step.first);
        if(arg(3)){check(arg(3),std::max<std::size_t>(asf.streams.size(),1)*2);for(std::size_t n=0;n<asf.streams.size();++n)put(arg(3)+n*2,asf.streams[n],16);}
        if(arg(4)){check(arg(4),std::max<std::size_t>(asf.streams.size(),1)*4);for(std::size_t n=0;n<asf.streams.size();++n)put(arg(4)+n*4,step.second[n]);}
    }else if(name=="SL_BitrateToStepNumber"){
        // 不超過指定位元率的最高階段；全部超過時為第 0 階段。
        check(arg(2),4);std::size_t chosen=0;for(std::size_t n=0;n<asf.steps.size();++n)if(asf.steps[n].first<=d(1))chosen=n;put(arg(2),chosen);
    }else if(name=="SL_SetStreamSelectorFlags"){require(!(d(1)&~3U),invalid);asf.flags=d(1);}
}else if(name.starts_with("IX_")){
    // IMFASFIndexer：寫入時以 GenerateIndexEntries 逐封包建立 Index Object（帶串流編號，非視訊串流也可；與 WM 寫入器共用
    // wm::AsfIndexer 的關鍵畫面追蹤，WM 寫入器輸出 Simple Index），CommitIndex 後
    // 以 GetIndexWriteSpace／GetCompletedIndex 取出；讀取時以 SetIndexByteStreams 讀入檔尾索引（Simple Index 或 Index Object），
    // GetSeekPositionForValue 以時間查資料區中的位移。只支援時間索引（GUID_NULL）；時間碼索引一律視為不存在。
    require(item->kind==mf::AsfIndexer,no_interface);auto& asf=asf_state(*item);
    const auto ready=[&]{require(!asf.index_header.empty(),not_initialized);};
    // ASF_INDEX_IDENTIFIER（GUID＋WORD 串流編號，20 位元組）：只接受時間索引，回傳串流編號或空值（時間碼索引）。
    const auto identifier=[&](std::uint64_t address)->std::optional<std::uint16_t>{
        require(address!=0,invalid);const auto type=guid(address);const auto number=static_cast<std::uint16_t>(memory.load(GuestAddress{address+16},16));
        if(type!=Guid{})return std::nullopt;
        require(std::find(asf.index_all.begin(),asf.index_all.end(),number)!=asf.index_all.end(),asf_invalid_stream);return number;};
    if(name=="IX_SetFlags"){
        // 只能在 Initialize 之前設定。
        require(asf.index_header.empty(),asf_invalid_request);require(!(d(1)&~7U),invalid);asf.flags=d(1);
    }else if(name=="IX_GetFlags"){require(arg(1)!=0,invalid);put(arg(1),asf.flags);}
    else if(name=="IX_Initialize"){
        // 封包大小必須固定（最小＝最大）；預設為標頭中每個視訊串流以 1 秒間隔建立索引。
        require(arg(1)!=0,invalid);require(asf.index_header.empty(),0xc00d4650U);
        auto info=object(arg(1),mf::AsfContentInfo);auto& source=asf_state(*info);
        std::vector<std::uint8_t> bytes=source.parsed_bytes;if(bytes.empty())bytes=asf_generate_header(*info);
        require(bytes.size()>=30,asf_invalid_data_status);const auto header_size=asf_le32(bytes,16);
        require(header_size>=30 && header_size<=bytes.size(),asf_invalid_data_status);
        wm::Header header;
        try{header=wm::parse_header(std::span(bytes).first(header_size));}catch(const std::exception&){throw Failure{asf_invalid_data_status};}
        require(header.file_properties && header.min_packet==header.max_packet && header.max_packet>=24U,0xc00d36bbU); // MF_E_UNEXPECTED
        bytes.resize(header_size+50U); // Data Object 開頭只是讓 wm::AsfIndexer 找到標頭結尾。
        auto indexer=std::make_shared<wm::AsfIndexer>();
        try{indexer->header(bytes);}catch(const std::exception&){throw Failure{asf_invalid_data_status};}
        std::vector<std::uint16_t> all;for(const auto& stream:header.streams)all.push_back(static_cast<std::uint16_t>(stream.number));
        asf.index_all=std::move(all);asf.index_video=indexer->video_streams();asf.index_config.clear();
        for(const auto number:asf.index_video)asf.index_config.emplace_back(number,0U);
        asf.index_packet=header.max_packet;asf.indexer=std::move(indexer);asf.index_header=std::move(bytes);
    }else if(name=="IX_GetIndexPosition"){
        require(arg(1)!=0 && arg(2)!=0,invalid);check(arg(2),8);put(arg(2),asf_index_position(*object(arg(1),mf::AsfContentInfo)),64);
    }else if(name=="IX_SetIndexByteStreams"){
        // 目前只支援一個索引串流（MFCreateASFIndexerByteStream 取得、從索引開頭起算）；讀入後即可查詢。
        ready();require(arg(1)!=0 || d(2)==0,invalid);require(d(2)<=1,invalid);
        if(!d(2)){asf.read_index.clear();asf.index_streams=0;}
        else{
            const auto stream=memory.load(GuestAddress{arg(1)},bits);require(stream!=0,invalid);
            const auto bytes=asf_stream_contents(stream);
            asf.read_index=asf_parse_index(bytes,asf.index_video,asf.index_packet);asf.index_streams=1;
        }
    }else if(name=="IX_GetIndexByteStreamCount"){require(arg(1)!=0,invalid);put(arg(1),asf.index_streams);}
    else if(name=="IX_GetIndexStatus"){
        // (pIndexIdentifier, pfIsIndexed, pbIndexDescriptor, pcbIndexDescriptor)：描述為 ASF_INDEX_DESCRIPTOR（92 位元組）。
        // 讀取模式看讀入的索引，寫入模式看設定要建立索引的串流。
        ready();require(arg(2)!=0,invalid);const auto number=identifier(arg(1));
        std::optional<std::uint64_t> interval;constexpr std::uint16_t per_entry=4;
        if(number){
            if(asf.index_streams){if(const auto found=asf.read_index.find(*number);found!=asf.read_index.end())interval=found->second.first;}
            else for(const auto& [stream,every]:asf.index_config)if(stream==*number)interval=every?every:10000000U;
        }
        put(arg(2),interval?1U:0U);
        if(arg(4)){
            const auto capacity=d(4)?memory.load(GuestAddress{arg(4)},32):0U;put(arg(4),92U);
            if(arg(3) && capacity>=92U){
                memory.fill(GuestAddress{arg(3)},0,92);memory.write(GuestAddress{arg(3)},data(arg(1),20));put(arg(3)+20,per_entry,16);
                put(arg(3)+88,interval?static_cast<std::uint32_t>(std::min<std::uint64_t>(*interval/10000U,0xfffffffeU)):0xffffffffU);
            }else if(interval)throw Failure{small};
        }
    }else if(name=="IX_SetIndexStatus"){
        // (pbIndexDescriptor, cbIndexDescriptor, fGenerateIndex)：開始產生索引項目後不能再改；間隔以毫秒表示，
        // MFASFINDEXER_NO_FIXED_INTERVAL 表示預設 1 秒。每個項目固定 4 位元組（Index Object），cPerEntryBytes 不影響輸出。
        ready();require(!asf.index_started && !asf.committed,asf_invalid_request);require(arg(1)!=0 && d(2)>=92U,invalid);
        const auto number=identifier(arg(1));require(number.has_value(),0x80004001U);
        const auto ms=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(1)+88},32));
        const std::uint64_t interval=ms==0xffffffffU || ms==0?0U:std::uint64_t{ms}*10000U;
        auto& list=asf.index_config;
        list.erase(std::remove_if(list.begin(),list.end(),[&](const auto& entry){return entry.first==*number;}),list.end());
        if(d(3)){
            list.emplace_back(*number,interval);
            // 輸出依標頭中的串流順序。
            std::stable_sort(list.begin(),list.end(),[&](const auto& a,const auto& b){
                return std::find(asf.index_all.begin(),asf.index_all.end(),a.first)<std::find(asf.index_all.begin(),asf.index_all.end(),b.first);});
        }
    }else if(name=="IX_GetSeekPositionForValue"){
        // (pvarValue, pIndexIdentifier, pcbOffsetWithinData, phnsApproxTime, pdwPayloadNumberOfStreamWithinPacket)：值為 VT_I8 的
        // 呈現時間（100 奈秒，不含 Preroll）。索引項目以含 Preroll 的時間排列；超出範圍時回報 MF_E_ASF_OUTOFRANGE，
        // 反向播放模式下改回傳 MFASFINDEXER_READ_FOR_REVERSEPLAYBACK_OUTOFDATASEGMENT。payload 編號無從得知，一律為 0。
        ready();require(arg(1)!=0 && arg(3)!=0,invalid);require(asf.index_streams!=0,0xc00d4656U);
        const auto number=identifier(arg(2));require(number.has_value(),0xc00d4656U);
        const auto found=asf.read_index.find(*number);require(found!=asf.read_index.end() && !found->second.second.empty(),0xc00d4656U);
        require(memory.load(GuestAddress{arg(1)},16)==20U,invalid);
        const auto value=std::bit_cast<std::int64_t>(memory.load(GuestAddress{arg(1)+8},64));require(value>=0,0xc00d3a9dU);
        const auto preroll=asf.indexer->preroll()<=UINT64_MAX/10000U?asf.indexer->preroll()*10000U:UINT64_MAX;
        const auto& [interval,offsets]=found->second;
        const auto target=static_cast<std::uint64_t>(value)>UINT64_MAX-preroll?UINT64_MAX:static_cast<std::uint64_t>(value)+preroll;
        const auto slot=target/interval;check(arg(3),8);
        if(slot>=offsets.size()){
            require(asf.flags&2U,0xc00d3a9dU);put(arg(3),UINT64_MAX,64);
            if(arg(4))put(arg(4),UINT64_MAX,64);if(arg(5))put(arg(5),0);
        }else{
            put(arg(3),offsets[static_cast<std::size_t>(slot)],64);
            if(arg(4)){const auto time=slot*interval;put(arg(4),time>preroll?time-preroll:0U,64);}
            if(arg(5))put(arg(5),0);
        }
    }else if(name=="IX_GenerateIndexEntries"){
        // 樣本是多工器輸出的一個完整封包；需設定 MFASF_INDEXER_WRITE_NEW_INDEX。
        require(arg(1)!=0,invalid);ready();require((asf.flags&1U) && !asf.committed,asf_invalid_request);
        const auto bytes=sample_bytes(*object(arg(1),mf::Sample));require(bytes.size()==asf.index_packet,invalid);
        if(!asf.index_started){asf.indexer->configure(asf.index_config);asf.index_started=true;}
        asf.indexer->packet(bytes);
    }else if(name=="IX_CommitIndex"){
        // 依內容資訊（或 Initialize 時的標頭）的播放長度產生 Index Object；之後不再接受新的項目。
        ready();require((asf.flags&1U) && !asf.committed,asf_invalid_request);
        std::vector<std::uint8_t> header=asf.index_header;
        if(arg(1)){auto& source=asf_state(*object(arg(1),mf::AsfContentInfo));if(!source.parsed_bytes.empty())header=source.parsed_bytes;}
        if(!asf.index_started){asf.indexer->configure(asf.index_config);asf.index_started=true;}
        asf.completed=asf.indexer->index_objects(asf.indexer->play_duration(header));asf.committed=true;
    }else if(name=="IX_GetIndexWriteSpace"){require(arg(1)!=0,invalid);require(asf.committed,0xc00d4655U);put(arg(1),asf.completed.size(),64);}
    else if(name=="IX_GetCompletedIndex"){
        // (pIIndexBuffer, cbOffsetWithinIndex)：從位移處複製到緩衝區容量為止，設定目前長度。
        require(arg(1)!=0,invalid);require(asf.committed,0xc00d4655U);require(arg(2)<=asf.completed.size(),invalid);
        auto buffer=object(arg(1),mf::Buffer);
        const auto count=static_cast<std::uint32_t>(std::min<std::uint64_t>(asf.completed.size()-arg(2),buffer->maximum));
        map_buffer(*buffer,true,true);
        if(count)memory.write(GuestAddress{buffer->data},std::span(asf.completed).subspan(static_cast<std::size_t>(arg(2)),count));
        buffer->length=count;flush_buffer(*buffer,true);
    }
}else if(name.starts_with("MU_")){
    // IMFASFMultiplexer：樣本依呼叫順序交給共用的 wm::AsfMuxer（與 WM 寫入器同一份封包格式），完成的封包排隊等 GetNextPacket；
    // 不依送出時間重新交錯（同步容許時間只記錄）。Flush 送出未滿的封包，End 把最終標頭寫回內容資訊。
    require(item->kind==mf::AsfMultiplexer,no_interface);auto& asf=asf_state(*item);
    const auto ready=[&]{require(asf.muxer!=nullptr,not_initialized);};
    if(name=="MU_Initialize"){
        require(arg(1)!=0,invalid);auto& info=*object(arg(1),mf::AsfContentInfo);auto [muxer,content]=asf_muxer_for(info);
        asf_state(info).final_header.clear(); // 新一輪多工：GenerateHeader 改回由設定檔產生的廣播標頭
        asf.mux_stats.clear();for(const auto& stream:muxer->streams())asf.mux_stats[stream.number]={0,0};
        asf.muxer=std::move(muxer);asf.mux_content=std::move(content);asf.mux_out.clear();asf.mux_ended=false;
    }else if(name=="MU_SetFlags"){require(!(d(1)&~1U),invalid);asf.flags=d(1);}
    else if(name=="MU_GetFlags"){require(arg(1)!=0,invalid);put(arg(1),asf.flags);}
    else if(name=="MU_ProcessSample"){
        // (wStreamNumber, pISample, hnsTimestampAdjust)：時間加上調整值後不可為負；還有封包沒取出時回報 MF_E_NOTACCEPTING。
        ready();require(arg(2)!=0,invalid);require(!asf.mux_ended,asf_invalid_request);
        const auto number=static_cast<std::uint16_t>(d(1)&0xffffU);require(asf.mux_stats.contains(number),asf_invalid_stream);
        require(asf.mux_out.empty(),0xc00d36b5U);
        auto sample=object(arg(2),mf::Sample);
        require(sample->time.has_value(),0xc00d36c8U);  // MF_E_NO_SAMPLE_TIMESTAMP
        const auto adjust=std::bit_cast<std::int64_t>(arg(3));const auto base=std::bit_cast<std::int64_t>(*sample->time);
        require(adjust>=0?base<=INT64_MAX-adjust:base>=INT64_MIN-adjust,invalid);
        const auto at=base+adjust;require(at>=0,invalid);
        const bool key=attribute_scalar(*sample,mf::MFSampleExtension_CleanPoint)!=0;
        const auto bytes=sample_bytes(*sample);std::vector<std::vector<std::uint8_t>> packets;
        try{asf.muxer->write(number,static_cast<std::uint64_t>(at),sample->duration.value_or(0U),key,bytes,packets);}
        catch(const std::exception&){++asf.mux_stats[number].second;throw Failure{invalid};}
        ++asf.mux_stats[number].first;for(auto& packet:packets)asf.mux_out.push_back(std::move(packet));
    }else if(name=="MU_GetNextPacket"){
        // 樣本時間為封包的送出時間；還有封包時狀態為 ASF_STATUSFLAGS_INCOMPLETE，沒有時成功並傳回 NULL。
        ready();require(arg(1)!=0 && arg(2)!=0,invalid);out(arg(2));put(arg(1),0);
        if(!asf.mux_out.empty()){
            auto packet=std::move(asf.mux_out.front());asf.mux_out.pop_front();
            const auto send=mf::asf_detail::packet_header(packet,packet.size()).send_time;
            put(arg(2),bytes_sample(packet,std::uint64_t{send}*10000U,std::nullopt),bits);put(arg(1),asf.mux_out.empty()?0U:1U);
        }
    }else if(name=="MU_Flush"){
        ready();std::vector<std::vector<std::uint8_t>> packets;asf.muxer->close(packets);for(auto& packet:packets)asf.mux_out.push_back(std::move(packet));
    }else if(name=="MU_End"){
        // 要先 Flush 並取完封包；最終標頭（封包數、播放與送出長度、Seekable）寫回內容資訊，之後 GenerateHeader 傳回它。
        ready();require(arg(1)!=0,invalid);require(!asf.mux_ended,asf_invalid_request);
        std::vector<std::vector<std::uint8_t>> rest;asf.muxer->close(rest);
        if(!rest.empty() || !asf.mux_out.empty()){for(auto& packet:rest)asf.mux_out.push_back(std::move(packet));throw Failure{0xc00d4653U};}
        auto info=object(arg(1),mf::AsfContentInfo);auto& target=asf_state(*info);
        std::vector<std::uint8_t> header;
        try{header=asf.muxer->header(asf.mux_content,true,0);}catch(const std::exception&){throw Failure{asf_invalid_data_status};}
        require(header.size()>=80U && header.size()<=asf_header_limit,asf_invalid_data_status);
        const auto size=static_cast<std::size_t>(header.size()-50U);
        std::shared_ptr<const wm::Header> parsed;
        try{parsed=std::make_shared<const wm::Header>(wm::parse_header(std::span(header).first(size)));}catch(const std::exception&){throw Failure{asf_invalid_data_status};}
        target.parsed=std::move(parsed);target.parsed_bytes.assign(header.begin(),header.begin()+static_cast<std::ptrdiff_t>(size));
        target.header_size=size;target.data_length=asf.muxer->packets()*asf.muxer->packet_size();target.final_header=std::move(header);
        target.header.clear();target.filled.clear();target.filled_count=0;asf.mux_ended=true;
    }else if(name=="MU_GetStatistics"){
        ready();require(arg(2)!=0,invalid);const auto found=asf.mux_stats.find(static_cast<std::uint16_t>(d(1)&0xffffU));
        require(found!=asf.mux_stats.end(),asf_invalid_stream);put(arg(2),found->second.first);put(arg(2)+4,found->second.second);
    }else if(name=="MU_SetSyncTolerance"){asf.sync_tolerance=d(1);}
}
