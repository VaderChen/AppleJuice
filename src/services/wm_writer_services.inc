// WMCreateWriter 的寫入器與檔案接收端（windows_wmvcore.cpp 的 invoke_wmvcore 內含入，沿用其區域輔助函式與 wm_profile_services.inc 的
// object_settings）：
// - 寫入器版面 [IWMWriter, IWMWriterAdvanced3, IWMHeaderInfo3]，以 QueryInterface 互相取得。IWMHeaderInfo3 與讀取器、中繼資料編輯器
//   共用（串流與語言取自 SetProfile 的設定檔），只能在 BeginWriting 之前修改；SetProfile 依官方文件清除先前設定的屬性。寫入器不支援
//   標記（AddMarker／RemoveMarker 回 E_NOTIMPL）。
// - 本引擎沒有 Windows Media 編碼器：每條設定檔串流一個輸入，輸入格式只能是串流本身的格式（GetInputFormat 只列出它，SetInputProps
//   其他格式回 NS_E_INVALID_INPUT_FORMAT），樣本原樣寫入；SetInputProps(NULL) 的輸入以 WriteStreamSample 寫入。設定檔的串流可以是
//   未壓縮（PCM、RGB／YUV）或應用程式已壓縮的格式。輸入設定（SetInputSetting）只保存，不影響寫入。
// - 多工（wm_asf_mux.hpp）：封包 3200 位元組、Preroll 為串流緩衝時間的最大值；完成的封包以資料單元交付給每個接收端。BeginWriting
//   送出標頭（Broadcast），EndWriting 送出最後的資料單元、最終標頭（大小相同）與 OnEndWriting。
// - 接收端：SetOutputFilename 建立本引擎的檔案接收端（GetSink 第 0 個；IWMWriterSink／IWMWriterFileSink；再次呼叫時由同一個接收端
//   開新檔），在宿主端直接寫檔，結束時建立 Simple Index（每條視訊串流一個；有視訊串流沒有關鍵畫面時不設 Seekable）。AddSink 加入的客體 IWMWriterSink 經方法表呼叫（AllocateDataUnit 取得緩衝區，失敗時改用本引擎的 INSSBuffer）。
//   同一時間只有一個呼叫在交付，其他執行緒的呼叫只把資料單元排入佇列，由交付中的呼叫一併送出。交付被取消（執行緒在接收端回呼中
//   結束）時，本引擎檔案接收端的部分立即在宿主端完成，客體接收端的部分留在佇列。WMCreateWriterFileSink 等工廠函式
//   不在公開標頭中，不匯出。
// - 即時來源（SetLiveSource）與同步容許範圍（SetSyncTolerance）只保存：樣本寫入時立即多工，不阻擋也不丟棄（不回 NS_E_LATE_OPERATION、
//   NS_E_TOO_MUCH_DATA）。IWMWriterPostView 與 IWMWriterPreprocess（需要編碼器）不提供。官方文件的 NS_E_INVALID_STATE 不在公開標頭中，
//   狀態不符時回 ASF_E_INVALIDSTATE。
    if(family=="internal-wm-writer" || family=="internal-wm-writer-advanced" || family=="internal-wm-file-sink" || writer_unknown){
        const bool may_suspend=name=="BeginWriting" || name=="EndWriting" || name=="WriteSample" || name=="WriteStreamSample" || name=="AddSink" ||
            name=="RemoveSink" || name=="GetSink" || name=="Release" || name=="SetOutputFilename" || name=="OnHeader" || name=="OnDataUnit";
        // 協程完成後的重入：先取走自己的續行再查物件（物件可能已在協程期間被最終 Release）。
        if(may_suspend && service_callback::completed(this,threads_.current,service.symbol,state))
            return nested_continuation(state,memory,service.symbol,[](GuestState&,GuestMemory&)->service_callback::Task<std::optional<std::uint32_t>>{throw HostCallFault("服務續行重播不應重新建立");});
        using Kind=WmvcoreState::Delivery::Kind;
        const auto buffer_table=vtable("internal-wm-buffer");
        // 交付佇列與前置步驟（WriterJob）：只涉及本引擎的檔案接收端時在宿主端完成，需要呼叫客體物件時以協程執行。
        const auto run=[&](std::shared_ptr<WmvcoreState::Writer> holder,WriterJob job)->std::optional<std::uint32_t>{
            auto* const wp=holder.get();
            const auto guest_sink=[&](std::uint64_t k){return s.file_sinks.find(k)==s.file_sinks.end();};
            const bool guest=job.add_ref || job.buffer || (wp && !wp->delivering &&
                std::any_of(wp->queue.begin(),wp->queue.end(),[&](const WmvcoreState::Delivery& d){return std::any_of(d.sinks.begin(),d.sinks.end(),guest_sink);}));
            if(!guest){
                if(!wp)return done(job.result);
                if(!wp->delivering)while(!wp->queue.empty()){
                    const auto d=std::move(wp->queue.front());wp->queue.pop_front();
                    for(const auto k:d.sinks){
                        const auto sink=s.file_sinks.find(k);if(sink==s.file_sinks.end())continue;
                        const auto keep=sink->second;
                        if(d.kind==Kind::Release){
                            if(--keep->references)continue;
                            if(keep->file)(void)keep->file->flush();
                            s.file_sinks.erase(sink);(void)free_heap(memory,k,state);continue;
                        }
                        if(const auto status=deliver_file_sink(*keep,d);status && !wp->status)wp->status=status;
                    }
                }
                return done(finish_writer_job(*wp,job,job.result));
            }
            return nested_continuation(state,memory,service.symbol,[this,service,holder,job,buffer_table](GuestState& gs,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                const WindowsCall call(gs,m,service);auto* const writer=holder.get();auto& ws=*wmvcore_;
                const unsigned width=x86_?4U:8U;const auto pointer_bits=static_cast<std::uint8_t>(width*8);
                const auto method=[&m,width,pointer_bits](std::uint64_t object,unsigned slot){return m.load(GuestAddress{m.load(GuestAddress{object},pointer_bits)+slot*width},pointer_bits);};
                std::uint32_t result=job.result;
                // 暫存區在任何客體呼叫之前配置；失敗時撤銷呼叫端已完成的前置步驟（GetSink 的輸出、AddSink 加入的接收端、BeginWriting 的
                // 寫入狀態與排入的標頭）。
                struct Scratch {WindowsServices& self;GuestState& state;GuestMemory& memory;std::uint64_t pointer;~Scratch(){if(pointer)(void)self.free_heap(memory,pointer,state);}}
                    cleanup{*this,gs,m,allocate_heap(m,32)};
                const auto scratch=cleanup.pointer;
                if(!scratch){
                    if(job.clear)m.store(GuestAddress{job.clear},pointer_bits,0);
                    if(writer && job.added)if(const auto at=std::find(writer->sinks.begin(),writer->sinks.end(),job.add_ref);at!=writer->sinks.end())writer->sinks.erase(at);
                    if(writer && job.begin){
                        if(!writer->queue.empty() && writer->queue.back().kind==Kind::Header)writer->queue.pop_back();
                        if(!writer->status)writer->status=e_outofmemory;
                    }
                    call.return_to(gs,writer?finish_writer_job(*writer,job,e_outofmemory):e_outofmemory);co_return std::nullopt;
                }
                if(job.add_ref)(void)co_await service_callback::call(method(job.add_ref,1),{job.add_ref}); // 接收端已列入清單，AddRef 在返回應用程式之前完成
                if(job.buffer){
                    // INSSBuffer::GetBufferAndLength(ppdwBuffer, pdwLength)
                    m.store(GuestAddress{scratch},pointer_bits,0);m.store(GuestAddress{scratch+8},32,0);
                    const auto hr=static_cast<std::uint32_t>(co_await service_callback::call(method(job.buffer,7),{job.buffer,scratch,scratch+8}));
                    const auto data=m.load(GuestAddress{scratch},pointer_bits);const auto length=m.load(GuestAddress{scratch+8},32);
                    if((hr&0x80000000U) || (length && !data))result=e_invalidarg;
                    else if(length>mf::asf_max_object)result=ns_invalid_data;
                    else{
                        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(length));if(length)m.read(GuestAddress{data},bytes);
                        if(job.sink){
                            const auto sink=ws.file_sinks.find(job.sink);
                            result=sink==ws.file_sinks.end()?e_unexpected:job.header?sink_header(*sink->second,bytes):sink_data(*sink->second,bytes);
                        }else if(writer)result=writer_sample(*writer,job.number,job.time,job.duration,job.flags,bytes);
                    }
                }
                // 本引擎的 INSSBuffer：交付後歸還寫入器的參考（接收端要保留須自行 AddRef）。
                const auto make_buffer=[&](std::span<const std::uint8_t> bytes)->std::uint64_t{
                    if(!buffer_table || bytes.size()>UINT32_MAX-16U)return 0;
                    const auto buffer=allocate_heap(m,16U+std::max<std::uint64_t>(bytes.size(),1));if(!buffer)return 0;
                    m.store(GuestAddress{buffer},pointer_bits,buffer_table);if(!bytes.empty())m.write(GuestAddress{buffer+16},bytes);
                    ws.buffers.emplace(buffer,WmvcoreState::Buffer{1,static_cast<std::uint32_t>(bytes.size()),static_cast<std::uint32_t>(bytes.size())});
                    return buffer;};
                const auto drop_buffer=[&](std::uint64_t buffer){
                    const auto f=ws.buffers.find(buffer);if(f==ws.buffers.end() || --f->second.references)return;
                    ws.buffers.erase(f);(void)free_heap(m,buffer,gs);};
                // 本引擎緩衝區的參考：交付完成或協程被取消時歸還。
                struct Hold {const decltype(drop_buffer)& drop;std::uint64_t buffer{};~Hold(){if(buffer){try{drop(buffer);}catch(...){}}}};
                if(writer && !writer->delivering){
                    struct Delivering {WmvcoreState::Writer& target;~Delivering(){target.delivering=false;}} guard{*writer};writer->delivering=true;
                    // 取消（執行緒在接收端回呼中結束、回捲）時：目前項目還沒開始交付的接收端與佇列中其餘的項目，本引擎檔案接收端的部分立即在
                    // 宿主端完成（檔案照常收尾與關閉），客體接收端的部分放回佇列（寫入器仍在使用時由下一個呼叫交付；最終 Release 之後沒有
                    // 呼叫接手，這些客體接收端的參考不會歸還）；交付中取得的客體資料單元排一個 Release。delivering 在這之後才清除。
                    struct Pending {
                        WindowsServices& self;GuestState& state;GuestMemory& memory;WmvcoreState::Writer& target;
                        WmvcoreState::Delivery item{};std::size_t next{};bool active{};std::uint64_t pending_unit{};
                        ~Pending(){
                            if(!active)return;
                            try{
                                auto& states=*self.wmvcore_;std::deque<WmvcoreState::Delivery> rest;
                                item.sinks.erase(item.sinks.begin(),item.sinks.begin()+static_cast<std::ptrdiff_t>(std::min(next,item.sinks.size())));
                                rest.push_back(std::move(item));
                                while(!target.queue.empty()){rest.push_back(std::move(target.queue.front()));target.queue.pop_front();}
                                if(pending_unit)target.queue.push_back(WmvcoreState::Delivery{WmvcoreState::Delivery::Kind::Release,{},{pending_unit}});
                                for(auto& queued:rest){
                                    std::vector<std::uint64_t> guests;
                                    for(const auto sink_object:queued.sinks){
                                        const auto known=states.file_sinks.find(sink_object);if(known==states.file_sinks.end()){guests.push_back(sink_object);continue;}
                                        const auto kept=known->second;
                                        if(queued.kind==WmvcoreState::Delivery::Kind::Release){
                                            if(--kept->references)continue;
                                            if(kept->file)(void)kept->file->flush();
                                            states.file_sinks.erase(known);(void)self.free_heap(memory,sink_object,state);continue;
                                        }
                                        if(const auto failure=deliver_file_sink(*kept,queued);failure && !target.status)target.status=failure;
                                    }
                                    if(!guests.empty()){queued.sinks=std::move(guests);target.queue.push_back(std::move(queued));}
                                }
                            }catch(...){}
                        }
                    } pending{*this,gs,m,*writer};
                    while(!writer->queue.empty()){
                        pending.item=std::move(writer->queue.front());writer->queue.pop_front();pending.next=0;pending.active=true;
                        const auto& d=pending.item;
                        for(std::size_t position=0;position<d.sinks.size();++position){
                            const auto k=d.sinks[position];pending.next=position+1;
                            if(const auto sink=ws.file_sinks.find(k);sink!=ws.file_sinks.end()){
                                const auto keep=sink->second;
                                if(d.kind==Kind::Release){
                                    if(--keep->references)continue;
                                    if(keep->file)(void)keep->file->flush();
                                    ws.file_sinks.erase(sink);(void)free_heap(m,k,gs);continue;
                                }
                                if(const auto status=deliver_file_sink(*keep,d);status && !writer->status)writer->status=status;
                                continue;
                            }
                            // IWMWriterSink：QueryInterface、AddRef、Release、OnHeader、IsRealTime、AllocateDataUnit、OnDataUnit、OnEndWriting
                            if(d.kind==Kind::Header){
                                Hold held{drop_buffer,make_buffer(d.bytes)};if(!held.buffer){if(!writer->status)writer->status=e_outofmemory;continue;}
                                (void)co_await service_callback::call(method(k,3),{k,held.buffer});
                            }else if(d.kind==Kind::Data){
                                const auto size=static_cast<std::uint32_t>(d.bytes.size());
                                m.store(GuestAddress{scratch},pointer_bits,0);
                                const auto hr=static_cast<std::uint32_t>(co_await service_callback::call(method(k,5),{k,size,scratch}));
                                std::uint64_t data_unit=(hr&0x80000000U)?0:m.load(GuestAddress{scratch},pointer_bits);bool own=false;pending.pending_unit=data_unit;
                                if(data_unit){
                                    // 應用程式配置的緩衝區：GetMaxLength 足夠時寫入 GetBuffer 並 SetLength，否則放開改用本引擎的緩衝區。
                                    m.store(GuestAddress{scratch+8},32,0);
                                    bool usable=!(static_cast<std::uint32_t>(co_await service_callback::call(method(data_unit,5),{data_unit,scratch+8}))&0x80000000U) &&
                                        m.load(GuestAddress{scratch+8},32)>=size;
                                    std::uint64_t data=0;
                                    if(usable){
                                        m.store(GuestAddress{scratch+16},pointer_bits,0);
                                        usable=!(static_cast<std::uint32_t>(co_await service_callback::call(method(data_unit,6),{data_unit,scratch+16}))&0x80000000U);
                                        data=m.load(GuestAddress{scratch+16},pointer_bits);usable=usable && data;
                                    }
                                    if(usable){if(!d.bytes.empty())m.write(GuestAddress{data},d.bytes);(void)co_await service_callback::call(method(data_unit,4),{data_unit,size});}
                                    else{pending.pending_unit=0;(void)co_await service_callback::call(method(data_unit,2),{data_unit});data_unit=0;}
                                }
                                Hold owned{drop_buffer,0};
                                if(!data_unit){data_unit=owned.buffer=make_buffer(d.bytes);own=true;}
                                if(!data_unit){if(!writer->status)writer->status=e_outofmemory;continue;}
                                (void)co_await service_callback::call(method(k,6),{k,data_unit});
                                if(!own){pending.pending_unit=0;(void)co_await service_callback::call(method(data_unit,2),{data_unit});}
                            }else if(d.kind==Kind::End)(void)co_await service_callback::call(method(k,7),{k});
                            else (void)co_await service_callback::call(method(k,2),{k});
                        }
                        pending.active=false;
                    }
                }
                call.return_to(gs,writer?finish_writer_job(*writer,job,result):result);co_return std::nullopt;
            });
        };

        // 檔案接收端開新檔：先關閉目前的檔案（尚未收尾的只關閉），同一路徑因此可以重新開啟；開檔失敗時接收端沒有檔案。
        const auto open_sink=[&](WmvcoreState::FileSink& opening,const std::string& location)->std::uint32_t{
            if(opening.file){(void)opening.file->flush();opening.file.reset();}
            opening.header.clear();opening.data=0;opening.indexer=wm::AsfIndexer{};opening.indexed=false;
            auto created=filesystem_.open_host(location,0xc0000000U,2,0,1);if(created.error || !created.file)return ns_file_open_failed;
            opening.file=std::move(created.file);return 0;};
        if(family=="internal-wm-file-sink"){
            // IWMWriterSink／IWMWriterFileSink：寫入器在宿主端直接呼叫；應用程式經 GetSink 取得後也可以自行呼叫。
            const auto found=s.file_sinks.find(arg(0));if(found==s.file_sinks.end())return done(name=="AddRef" || name=="Release"?0U:e_unexpected);
            const auto keep=found->second;auto& k=*keep;
            if(name=="QueryInterface")return done(query({{{iid_unknown,iid_writer_sink,iid_writer_file_sink},arg(0)}},k.references));
            if(name=="AddRef")return done(++k.references);
            if(name=="Release"){
                // 最終 Release 時檔案未經 OnEndWriting 收尾只關閉（內容仍可依實際長度讀取）。
                if(--k.references)return done(k.references);
                const auto object=found->first;if(k.file)(void)k.file->flush();s.file_sinks.erase(found);(void)free_heap(memory,object,state);return done(0);
            }
            if(name=="IsRealTime"){if(!arg(1))return done(e_invalidarg);store32(arg(1),0);return done(0);}
            if(name=="AllocateDataUnit"){
                if(!arg(2))return done(e_invalidarg);store_pointer(arg(2),0);
                const auto size=u32(1);if(size>UINT32_MAX-16U)return done(e_outofmemory);
                const auto buffer=create({"internal-wm-buffer"},std::max<std::uint64_t>(size,1));if(!buffer)return done(e_outofmemory);
                s.buffers.emplace(buffer,WmvcoreState::Buffer{1,size,size});store_pointer(arg(2),buffer);return done(0);
            }
            if(name=="OnHeader" || name=="OnDataUnit"){
                if(!arg(1))return done(e_invalidarg);const bool header=name=="OnHeader";
                if(const auto b=s.buffers.find(arg(1));b!=s.buffers.end()){
                    std::vector<std::uint8_t> bytes(b->second.length);if(!bytes.empty())memory.read(GuestAddress{arg(1)+16},bytes);
                    return done(header?sink_header(k,bytes):sink_data(k,bytes));
                }
                WriterJob job;job.buffer=arg(1);job.sink=arg(0);job.header=header;return run(nullptr,job);
            }
            if(name=="OnEndWriting")return done(sink_end(k));
            if(name=="Open"){
                // (pwszFilename)：建立（覆寫）檔案；先前開啟、尚未收尾的檔案只關閉。
                if(!arg(1))return done(e_invalidarg);
                const auto path=read_text(arg(1),32768);
                const auto host=!path.empty() && path.size()<=32767 && !url_form(path)?host_path(path):std::nullopt;if(!host)return done(ns_file_open_failed);
                return done(open_sink(k,*host));
            }
            return done(e_notimpl);
        }

        const auto offset=family=="internal-wm-writer"?0U:family=="internal-wm-writer-advanced"?unit:2U*unit;
        const auto base=arg(0)-offset;const auto found=s.writers.find(base);
        if(found==s.writers.end())return done(name=="AddRef" || name=="Release"?0U:e_unexpected);
        const auto holder=found->second;auto& w=*holder;auto& info=*w.info;
        if(name=="QueryInterface")return done(query({{{iid_unknown,iid_writer},base},{{iid_writer_advanced,iid_writer_advanced2,iid_writer_advanced3},base+unit},
            {{iid_header_info,iid_header_info2,iid_header_info3},base+2*unit}},w.references));
        if(name=="AddRef")return done(++w.references);
        if(name=="Release"){
            // 最終 Release：放開所有接收端（排在尚未交付的項目之後）；未結束的寫入不再收尾，檔案接收端只關閉檔案。
            if(--w.references)return done(w.references);
            w.writing=false;info.locked=false;
            if(!w.sinks.empty())w.queue.push_back(WmvcoreState::Delivery{Kind::Release,{},std::move(w.sinks)});
            w.sinks.clear();w.file_sink=0;
            s.readers.erase(base);s.writers.erase(found);(void)free_heap(memory,base,state);
            return run(holder,WriterJob{});
        }
        const auto profile_stream=[&](std::uint32_t input)->const wm::StreamSettings*{
            if(!w.profile || input>=w.profile->streams.size())return nullptr;return &w.profile->streams[input];};
        const auto stream_by_number=[&](std::uint32_t number)->const wm::StreamSettings*{
            if(!w.profile)return nullptr;for(const auto& st:w.profile->streams)if(st.number==number)return &st;return nullptr;};
        const auto create_input=[&](MediaType type,std::u16string connection,std::uint64_t out)->std::uint32_t{
            const auto object=create({"internal-wm-input-props"},0);if(!object)return e_outofmemory;
            s.props.emplace(object,WmvcoreState::Props{1,std::move(type),std::move(connection),true});store_pointer(out,object);return 0;};
        // 本引擎的檔案接收端在宿主端 AddRef；回傳是否需要呼叫客體的 AddRef。
        const auto host_add_ref=[&](std::uint64_t sink){if(const auto f=s.file_sinks.find(sink);f!=s.file_sinks.end()){++f->second->references;return true;}return false;};

        if(family=="internal-wm-writer"){
            if(name=="SetProfile" || name=="SetProfileByID"){
                if(w.writing)return done(asf_invalid_state);
                if(!arg(1))return done(e_invalidarg);
                if(name=="SetProfileByID")return done(ns_invalid_profile); // 系統設定檔（微軟內建資料）沒有安裝，與 LoadProfileByID 相同
                auto settings=object_settings(arg(1));if(!settings)return done(e_invalidarg);
                // 官方文件：沒有串流、多於一條腳本串流、頻寬共享不符回 NS_E_INVALIDPROFILE；串流編號超出 1～63、緩衝時間超過 100000 毫秒或
                // 格式不完整或不一致（valid_stream_format）回 NS_E_INVALID_STREAM。位元率不檢查（未壓縮或應用程式自行壓縮的串流不一定宣告）。
                if(settings->streams.empty() || settings->streams.size()>63)return done(ns_invalid_profile);
                std::set<std::uint16_t> numbers;unsigned scripts=0;std::vector<wm::MuxStream> streams;
                for(const auto& st:settings->streams){
                    if(st.number<1 || st.number>63 || st.buffer_window>100000)return done(ns_invalid_stream);
                    if(!numbers.insert(st.number).second)return done(ns_invalid_profile);
                    if(st.type.major==media_script && ++scripts>1)return done(ns_invalid_profile);
                    auto converted=mux_stream(st);if(!converted || !valid_stream_format(*converted))return done(ns_invalid_stream);
                    // Language List 每項最多 255 位元組、串流名稱最多 WORD 位元組（UTF-16 含結尾 0）。
                    if(converted->language.size()>126 || converted->name.size()>0x7ffe)return done(ns_invalid_stream);
                    streams.push_back(std::move(*converted));
                }
                for(const auto& sharing:settings->sharings)for(const auto n:sharing.streams)if(!numbers.count(n))return done(ns_invalid_profile);
                for(const auto& e:settings->exclusions)for(const auto n:e.streams)if(!numbers.count(n))return done(ns_invalid_profile);
                // IWMHeaderInfo 的串流、語言與 Preroll 改為新設定檔的內容；標記、腳本與編解碼器清單保留。
                info.attributes.clear();info.header.streams.clear();info.header.exclusions.clear();info.header.preroll=0;
                for(const auto& st:streams){
                    wm::StreamFormat f;f.number=st.number;f.major=st.type;f.format=st.specific;f.reliable=st.reliable;f.bitrate=st.bitrate;f.buffer_window=st.buffer_window;f.frame_time=st.frame_time;
                    info.header.streams.push_back(std::move(f));info.header.preroll=std::max<std::uint64_t>(info.header.preroll,st.buffer_window);
                }
                info.header.languages=wm::mux_languages(streams);
                for(const auto& e:settings->exclusions)info.header.exclusions.push_back(wm::Exclusion{e.type,e.streams});
                w.profile=std::move(*settings);w.inputs.assign(w.profile->streams.size(),{});
                return done(0);
            }
            if(name=="SetOutputFilename"){
                // 建立本引擎的檔案接收端並加入為第 0 個接收端（取代先前 SetOutputFilename 建立的那一個）；檔案在這裡建立（覆寫）。
                if(w.writing)return done(asf_invalid_state);
                if(!arg(1))return done(e_invalidarg);
                const auto path=read_text(arg(1),32768);
                const auto host=!path.empty() && path.size()<=32767 && !url_form(path)?host_path(path):std::nullopt;if(!host)return done(ns_file_open_failed);
                // 先前建立、仍在清單中且沒有待交付項目的檔案接收端改由它開新檔（與 IWMWriterFileSink::Open 相同，同一路徑可以重新設定）。
                if(w.file_sink && !w.delivering && std::find(w.sinks.begin(),w.sinks.end(),w.file_sink)!=w.sinks.end() &&
                   std::none_of(w.queue.begin(),w.queue.end(),[&](const WmvcoreState::Delivery& queued){return std::find(queued.sinks.begin(),queued.sinks.end(),w.file_sink)!=queued.sinks.end();}))
                    if(const auto existing=s.file_sinks.find(w.file_sink);existing!=s.file_sinks.end())return done(open_sink(*existing->second,*host));
                auto opened=filesystem_.open_host(*host,0xc0000000U,2,0,1);if(opened.error || !opened.file)return done(ns_file_open_failed);
                const auto object=create({"internal-wm-file-sink"},0);if(!object)return done(e_outofmemory);
                auto sink=std::make_shared<WmvcoreState::FileSink>();sink->file=std::move(opened.file);s.file_sinks.emplace(object,std::move(sink));
                if(w.file_sink)if(const auto at=std::find(w.sinks.begin(),w.sinks.end(),w.file_sink);at!=w.sinks.end()){
                    w.sinks.erase(at);w.queue.push_back(WmvcoreState::Delivery{Kind::Release,{},{w.file_sink}});
                }
                w.sinks.insert(w.sinks.begin(),object);w.file_sink=object;
                return run(holder,WriterJob{});
            }
            if(name=="GetInputCount"){if(!arg(1))return done(e_invalidarg);store32(arg(1),w.inputs.size());return done(0);}
            if(name=="GetInputProps" || name=="GetInputFormat"){
                // GetInputProps(dwInputNum, ppInput)：目前的輸入格式；GetInputFormat(dwInputNumber, dwFormatNumber, pProps)：只有一種格式（串流本身）。
                const bool format=name=="GetInputFormat";const auto out=arg(format?3:2);
                if(!out)return done(e_invalidarg);store_pointer(out,0);
                const auto* st=profile_stream(u32(1));if(!st || (format && u32(2)))return done(e_invalidarg);
                const auto& input=w.inputs[u32(1)];
                return done(create_input(!format && input.type?*input.type:st->type,st->connection,out));
            }
            if(name=="SetInputProps"){
                // (dwInputNum, pInput)：NULL 表示樣本已壓縮、以 WriteStreamSample 直接寫入（只能在 BeginWriting 之前）。非 NULL 在設定檔設定之後
                // 隨時可以呼叫（官方文件）；寫入期間輸入是否已壓縮不再改變，只更新格式。
                const auto* st=profile_stream(u32(1));if(!st)return done(e_invalidarg);
                auto& input=w.inputs[u32(1)];
                if(!arg(2)){if(w.writing)return done(e_unexpected);input.raw=true;input.type.reset();return done(0);}
                const auto p=s.props.find(arg(2));if(p==s.props.end() || !p->second.input)return done(e_invalidarg);
                if(!same_input(p->second.type,st->type))return done(ns_invalid_input_format);
                if(!w.writing)input.raw=false;
                input.type=p->second.type;return done(0);
            }
            if(name=="GetInputFormatCount"){
                if(!arg(2) || !profile_stream(u32(1)))return done(e_invalidarg);
                store32(arg(2),1);return done(0);
            }
            if(name=="BeginWriting"){
                if(w.writing || !w.profile || w.sinks.empty())return done(e_unexpected);
                std::vector<wm::MuxStream> streams;std::uint64_t preroll=0;
                for(const auto& st:w.profile->streams){
                    auto converted=mux_stream(st);if(!converted)return done(ns_invalid_output_format);
                    preroll=std::max<std::uint64_t>(preroll,converted->buffer_window);streams.push_back(std::move(*converted));
                }
                wm::MuxContent content;content.attributes=info.attributes;content.markers=info.header.markers;content.scripts=info.header.scripts;content.codecs=info.header.codecs;
                for(const auto& e:w.profile->exclusions)content.exclusions.push_back(wm::Exclusion{e.type,e.streams});
                std::vector<std::uint8_t> header;
                try{
                    w.mux=std::make_unique<wm::AsfMuxer>(std::move(streams),wm::stream_media::default_packet_size,preroll,random_file_id(),runtime_.system_filetime());
                    header=w.mux->header(content,false,0);
                }catch(const std::invalid_argument&){w.mux.reset();return done(ns_invalid_data);}
                w.content=std::move(content);w.writing=true;info.locked=true;w.stats.clear();w.status=0;
                w.queue.push_back(WmvcoreState::Delivery{Kind::Header,std::move(header),w.sinks});
                WriterJob job;job.begin=true;return run(holder,job);
            }
            if(name=="EndWriting"){
                if(!w.writing || !w.mux)return done(asf_invalid_state);
                std::vector<std::vector<std::uint8_t>> packets;w.mux->close(packets);
                for(auto& packet:packets)w.queue.push_back(WmvcoreState::Delivery{Kind::Data,std::move(packet),w.sinks});
                std::vector<std::uint8_t> header;
                try{header=w.mux->header(w.content,true,0);}catch(const std::invalid_argument&){header.clear();} // 開始時的標頭已通過檢查，這裡只是保險
                if(!header.empty())w.queue.push_back(WmvcoreState::Delivery{Kind::Header,std::move(header),w.sinks});
                w.queue.push_back(WmvcoreState::Delivery{Kind::End,{},w.sinks});
                w.writing=false;info.locked=false;
                WriterJob job;job.report=true;return run(holder,job);
            }
            if(name=="AllocateSample"){
                // (dwSampleSize, ppSample)：長度預設為整個緩衝區（應用程式可再 SetLength）。
                if(!arg(2))return done(e_invalidarg);store_pointer(arg(2),0);
                if(!w.writing)return done(ns_invalid_request);
                const auto size=u32(1);if(size>UINT32_MAX-16U)return done(e_outofmemory);
                const auto buffer=create({"internal-wm-buffer"},std::max<std::uint64_t>(size,1));if(!buffer)return done(e_outofmemory);
                s.buffers.emplace(buffer,WmvcoreState::Buffer{1,size,size});store_pointer(arg(2),buffer);return done(0);
            }
            if(name=="WriteSample"){
                // (dwInputNum, cnsSampleTime, dwFlags, pSample)
                if(!w.writing)return done(asf_invalid_state);
                const auto* st=profile_stream(u32(1));if(!st || !arg(4))return done(e_invalidarg);
                if(w.inputs[u32(1)].raw)return done(e_unexpected); // SetInputProps(NULL) 的輸入只接受 WriteStreamSample
                if(const auto b=s.buffers.find(arg(4));b!=s.buffers.end()){
                    std::vector<std::uint8_t> bytes(b->second.length);if(!bytes.empty())memory.read(GuestAddress{arg(4)+16},bytes);
                    if(const auto status=writer_sample(w,st->number,arg(2),std::nullopt,u32(3),bytes))return done(status);
                    return run(holder,WriterJob{});
                }
                WriterJob job;job.buffer=arg(4);job.number=st->number;job.time=arg(2);job.flags=u32(3);return run(holder,job);
            }
            if(name=="Flush")return done(0); // 官方文件：功能已移除，EndWriting 會完成需要的處理
            return done(e_notimpl);
        }

        // IWMWriterAdvanced／2／3
        if(name=="GetSinkCount"){if(!arg(1))return done(e_invalidarg);store32(arg(1),w.sinks.size());return done(0);}
        if(name=="GetSink"){
            if(!arg(2))return done(e_invalidarg);store_pointer(arg(2),0);
            if(u32(1)>=w.sinks.size())return done(e_invalidarg);
            const auto sink=w.sinks[u32(1)];store_pointer(arg(2),sink);
            if(host_add_ref(sink))return done(0);
            WriterJob job;job.add_ref=sink;job.clear=arg(2);return run(holder,job);
        }
        if(name=="AddSink"){
            if(!arg(1))return done(e_invalidarg);if(w.writing)return done(asf_invalid_state);
            const auto sink=arg(1);if(std::find(w.sinks.begin(),w.sinks.end(),sink)!=w.sinks.end())return done(0);
            w.sinks.push_back(sink);
            if(host_add_ref(sink))return done(0);
            WriterJob job;job.add_ref=sink;job.added=true;return run(holder,job);
        }
        if(name=="RemoveSink"){
            // (pSink)：NULL 移除全部；不在清單中回 S_FALSE。放開排在尚未交付的項目之後。
            if(w.writing)return done(asf_invalid_state);
            std::vector<std::uint64_t> removed;
            if(!arg(1)){removed=std::move(w.sinks);w.sinks.clear();}
            else{const auto at=std::find(w.sinks.begin(),w.sinks.end(),arg(1));if(at==w.sinks.end())return done(1);removed.push_back(*at);w.sinks.erase(at);}
            if(std::find(removed.begin(),removed.end(),w.file_sink)!=removed.end())w.file_sink=0;
            if(!removed.empty())w.queue.push_back(WmvcoreState::Delivery{Kind::Release,{},std::move(removed)});
            return run(holder,WriterJob{});
        }
        if(name=="WriteStreamSample"){
            // (wStreamNum, cnsSampleTime, msSampleSendTime（不使用）, cnsSampleDuration, dwFlags, pSample)：樣本原樣寫入；長度為 0 時由串流格式推算。
            if(!w.writing)return done(asf_invalid_state);
            const auto* st=stream_by_number(u16(1));if(!st || !arg(6))return done(e_invalidarg);
            std::optional<std::uint64_t> duration;if(arg(4))duration=arg(4);
            if(const auto b=s.buffers.find(arg(6));b!=s.buffers.end()){
                std::vector<std::uint8_t> bytes(b->second.length);if(!bytes.empty())memory.read(GuestAddress{arg(6)+16},bytes);
                if(const auto status=writer_sample(w,st->number,arg(2),duration,u32(5),bytes))return done(status);
                return run(holder,WriterJob{});
            }
            WriterJob job;job.buffer=arg(6);job.number=st->number;job.time=arg(2);job.duration=duration;job.flags=u32(5);return run(holder,job);
        }
        if(name=="SetLiveSource"){w.live=u32(1)!=0;return done(0);}
        if(name=="IsRealTime"){if(!arg(1))return done(e_invalidarg);store32(arg(1),0);return done(0);} // 樣本立即寫入，不需要即時遞送
        if(name=="GetWriterTime"){if(!arg(1))return done(e_invalidarg);store64(arg(1),w.mux?w.mux->written_end():0);return done(0);}
        if(name=="SetSyncTolerance"){w.tolerance=u32(1);return done(0);}
        if(name=="GetSyncTolerance"){if(!arg(1))return done(e_invalidarg);store32(arg(1),w.tolerance);return done(0);}
        if(name=="SetNonBlocking")return done(0);
        if(name=="GetStatistics" || name=="GetStatisticsEx"){
            // (wStreamNum（0 為整個檔案）, pStats)：位元率為位元／秒；取樣率依官方文件以 kHz 表示（每秒樣本數 ÷ 1000）；沒有丟棄。
            const bool ex=name=="GetStatisticsEx";
            if(ex && !w.writing)return done(ns_invalid_request);
            if(!arg(2))return done(e_pointer);
            const auto number=u16(1);if(number && !stream_by_number(number))return done(e_invalidarg);
            WmvcoreState::Writer::Stats total;std::uint64_t expected=0;
            for(const auto& [n,st]:w.stats)if(!number || n==number){total.samples+=st.samples;total.bytes+=st.bytes;total.first=std::min(total.first,st.first);total.last=std::max(total.last,st.last);}
            if(w.profile)for(const auto& st:w.profile->streams)if(!number || st.number==number)expected+=st.bitrate;
            const auto span=total.samples && total.last>total.first?total.last-total.first:0;
            const auto per_second=[&](double amount)->std::uint32_t{if(!span)return 0;return static_cast<std::uint32_t>(std::min(amount*1e7/static_cast<double>(span),4294967295.0));};
            const auto field=[&](std::span<std::uint8_t> out,std::size_t at,std::uint64_t value,unsigned size){for(unsigned n=0;n<size;++n)out[at+n]=static_cast<std::uint8_t>(value>>(n*8));};
            if(!ex){
                // WM_WRITER_STATISTICS：4 個 QWORD 計數、目前／平均／預期位元率、目前／平均／預期取樣率。
                std::array<std::uint8_t,56> out{};
                field(out,0,total.samples,8);field(out,8,total.bytes,8);
                const auto bitrate=per_second(static_cast<double>(total.bytes)*8.0);field(out,32,bitrate,4);field(out,36,bitrate,4);field(out,40,std::min<std::uint64_t>(expected,UINT32_MAX),4);
                const auto rate=per_second(static_cast<double>(total.samples))/1000U;field(out,44,rate,4);field(out,48,rate,4);field(out,52,rate,4);
                memory.write(GuestAddress{arg(2)},out);return done(0);
            }
            // WM_WRITER_STATISTICS_EX：含封包額外負擔的位元率（整個檔案以實際封包計算，單一串流加上每個 payload 的欄位）與丟棄統計（皆為 0）。
            std::array<std::uint8_t,28> out{};
            const double wire=!number && w.mux?static_cast<double>(w.mux->packets())*w.mux->packet_size():static_cast<double>(total.bytes)+static_cast<double>(total.samples)*17.0;
            field(out,0,per_second(wire*8.0),4);
            memory.write(GuestAddress{arg(2)},out);return done(0);
        }
        if(name=="GetInputSetting" || name=="SetInputSetting"){
            // GetInputSetting(dwInputNum, pszName, pType, pValue, pcbLength)；SetInputSetting(dwInputNum, pszName, Type, pValue, cbLength)。
            if(!w.profile)return done(ns_not_configured);
            const bool set=name=="SetInputSetting";
            if(u32(1)>=w.inputs.size() || !arg(2) || (set?!arg(4):(!arg(3) || !arg(5))))return done(e_invalidarg);
            const auto key=read_text(arg(2),1025);if(key.empty() || key.size()>1024)return done(e_invalidarg);
            auto& values=w.inputs[u32(1)].settings;
            const auto existing=std::find_if(values.begin(),values.end(),[&](const auto& item){return std::get<0>(item)==key;});
            if(!set){
                if(existing==values.end())return done(asf_not_found);
                const auto& value=std::get<2>(*existing);store32(arg(3),std::get<1>(*existing));
                if(!arg(4)){store16(arg(5),value.size());return done(0);}
                if(load16(arg(5))<value.size()){store16(arg(5),value.size());return done(asf_buffer_too_small);}
                if(!value.empty())memory.write(GuestAddress{arg(4)},value);store16(arg(5),value.size());return done(0);
            }
            // 寫入期間只能改這四個設定（官方文件）。
            if(w.writing && key!=u"DeinterlaceMode" && key!=u"InitialPatternForInverseTelecine" && key!=u"InterlacedCoding" && key!=u"JPEGCompressionQuality")
                return done(ns_invalid_request);
            const auto type=u32(3);const auto length=u16(5);constexpr std::array<std::size_t,7> fixed{4,0,0,4,8,2,16};
            if(type>6 || (fixed[type] && length!=fixed[type]) || (type==1 && length%2))return done(e_invalidarg);
            std::vector<std::uint8_t> value(length);if(length)memory.read(GuestAddress{arg(4)},value);
            if(existing!=values.end()){std::get<1>(*existing)=type;std::get<2>(*existing)=std::move(value);}
            else{if(values.size()>=0xffff)return done(e_invalidarg);values.emplace_back(key,type,std::move(value));}
            return done(0);
        }
        return done(e_notimpl);
    }
