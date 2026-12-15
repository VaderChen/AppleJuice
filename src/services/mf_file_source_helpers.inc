// 程序內登錄由 IMFActivate 持有；永久登錄則依目前程序的 WOW64 檢視，從使用者與機器的 CLSID 取得處理器。
const auto registered_source_handlers = [this](bool schemes, std::u16string_view filter, const auto& visit) {
    if (!registry_file_.empty() && !runtime_.network.external_io) throw HostCallFault("比較模式不允許持久登錄檔 I/O");
    const auto user = registry_current_user_path();
    auto& registry = runtime_.registry;
    RegistryTransaction transaction(registry, registry_file_, &registry_store_cache_, true);
    if (transaction.error) throw Failure{0x80070000U | transaction.error};
    for (const auto& root : {user, std::u16string(1, 2)}) {
        auto base = root + u"\\software\\microsoft\\windows media foundation\\" + (schemes ? u"schemehandlers" : u"bytestreamhandlers");
        const auto prefix = registry_view_path(std::move(base), registry_view(0, x86_)) + u"\\";
        const auto visit_key = [&](const auto& entry, std::u16string_view key) {
            try { (void)registry_security_access(entry.first, 1); }
            catch (const SecurityDescriptorError&) { return; }
            for (const auto& [value_name, value] : entry.second) {
                if (value.type == 1)
                    if (const auto id = parse_windows_guid(value_name, true)) visit(key, *id);
            }
        };
        if (!filter.empty()) {
            if (const auto it = registry.keys.find(prefix + std::u16string(filter)); it != registry.keys.end()) visit_key(*it, filter);
            continue;
        }
        for (auto it = registry.keys.lower_bound(prefix); it != registry.keys.end() && it->first.starts_with(prefix); ++it) {
            const auto key = std::u16string_view(it->first).substr(prefix.size());
            if (!key.empty() && key.find(u'\\') == key.npos) visit_key(*it, key);
        }
    }
};
// 依來源本身的 IMFAttributes 及 URL 選擇處理器；客體 COM 呼叫可暫停並在同一個續行內接續。
const auto select_source_handler = [&](std::u16string key, bool bytes, std::uint64_t stream) {
    return service_callback::invoke<std::uint64_t>(this, threads_.current, state, memory, "mf-select-source-handler", byte_stream_begin,
        [this, bytes, stream, key=std::move(key), registered_source_handlers](GuestState& s, GuestMemory& m) -> service_callback::Task<std::uint64_t> {
            const std::uint8_t width = x86_ ? 32 : 64;
            const auto method = [&](std::uint64_t target, unsigned slot) {
                const auto table = m.load(GuestAddress{target}, width);
                return m.load(GuestAddress{table + slot * (width / 8U)}, width);
            };
            GuestScratch scratch(*this, m, s);
            const auto block = scratch.allocate(48);
            if (!block) throw Failure{0x8007000eU};
            const auto output = block + 32;
            std::u16string mime;
            if (bytes && stream && !media_foundation_->objects.contains(stream)) {
                constexpr auto content_type = mf::guid(0xfc358289,0x3cb6,0x460c,{0xa4,0x24,0xb6,0x68,0x12,0x60,0x37,0x5a});
                // 本機 MIME 註冊名稱最長 1024 字元，登錄子機碼名稱的上限更短。
                const auto text = scratch.allocate(1025 * 2);
                if (!text) throw Failure{0x8007000eU};
                m.write(GuestAddress{block}, mf::iid_Attributes);
                const auto query = static_cast<std::uint32_t>(co_await service_callback::call_value(method(stream, 0), {stream, block, output}));
                const auto attributes = query ? 0 : m.load(GuestAddress{output}, width);
                if (attributes) {
                    m.write(GuestAddress{block}, content_type);
                    const auto read = static_cast<std::uint32_t>(co_await service_callback::call_value(method(attributes, 12),
                        {attributes, block, text, 1025, block + 44}));
                    (void)co_await service_callback::call_value(method(attributes, 2), {attributes});
                    if (!read && m.load(GuestAddress{block + 44}, 32) <= 1024) {
                        mime = read_utf16(m, GuestAddress{text}, 1025);
                        for (auto& c : mime) c = unicode_case_unit(c, false);
                    }
                }
            }
            std::vector<std::uint64_t> activations;
            for (const auto& h : media_foundation_->local_handlers) {
                const bool match = bytes ? ((!mime.empty() && mime == h.mime) ||
                                             (!key.empty() && !h.extension.empty() && std::u16string_view(key).substr(1) == h.extension))
                                         : (!key.empty() && key == h.scheme);
                if (match && std::find(activations.begin(), activations.end(), h.activate) == activations.end()) activations.push_back(h.activate);
            }
            const auto iid = bytes ? mf::iid_ByteStreamHandler : mf::iid_SchemeHandler;
            m.write(GuestAddress{block}, iid);
            for (auto activate : activations) {
                m.store(GuestAddress{output}, width, 0);
                const auto hr = static_cast<std::uint32_t>(co_await service_callback::call_value(method(activate, 33), {activate, block, output}));
                if (!hr) if (const auto handler = m.load(GuestAddress{output}, width)) co_return handler;
            }
            std::vector<WindowsGuid> classes;
            const auto collect = [&](std::u16string_view, const WindowsGuid& clsid) {
                if (std::find(classes.begin(), classes.end(), clsid) == classes.end()) classes.push_back(clsid);
            };
            if (!mime.empty()) registered_source_handlers(false, mime, collect);
            if (!key.empty()) registered_source_handlers(!bytes, key, collect);
            for (const auto& clsid : classes) {
                m.write(GuestAddress{block+16}, clsid);
                m.store(GuestAddress{output}, width, 0);
                const auto hr = static_cast<std::uint32_t>(co_await service_callback::call_value(resolve("ole32.dll", "CoCreateInstance").value,
                    {block+16, 0, 1, block, output}));
                if (!hr) if (const auto handler = m.load(GuestAddress{output}, width)) co_return handler;
            }
            co_return 0;
        });
};
// Resolver 與 Reader 共用已授權檔案、PCM 格式、媒體物件及回呼排程。
const auto open_media_stream=[&](std::uint64_t url,std::uint32_t flags){
    require(url!=0,pointer_error);auto path=read_utf16(memory,GuestAddress{url});require(!path.empty());
    if(path.size() >= mf::file_url_prefix.size() && std::equal(mf::file_url_prefix.begin(), mf::file_url_prefix.end(),
            path.begin(), [](char16_t expected, char16_t actual){ return expected == unicode_case_unit(actual, false); })){
        path.erase(0,mf::file_url_prefix.size());if(path.starts_with(u"localhost/"))path.erase(0,9);
        if(path.size()>=3 && path[0]==u'/' && path[2]==u':')path.erase(0,1);
        const auto encoded=utf16_to_utf8(path);std::string decoded;
        for(std::size_t i=0;i<encoded.size();++i){
            if(encoded[i]!='%'){decoded+=encoded[i];continue;}require(i+2<encoded.size());
            const auto digit=[](char c)->int{return c>='0' && c<='9'?c-'0':c>='a' && c<='f'?c-'a'+10:c>='A' && c<='F'?c-'A'+10:-1;};
            const int a=digit(encoded[i+1]),b=digit(encoded[i+2]);require(a>=0 && b>=0 && (a || b));decoded+=static_cast<char>(a*16+b);i+=2;
        }path=utf8_to_utf16(decoded);
        require(path.size()>=3 && path[1]==u':' && (path[2]==u'/' || path[2]==u'\\'),0xc00d36c3U);
    }else require(path.find(u"://")==std::u16string::npos,0xc00d36c3U);
    const auto access=(flags&0x20000U?0x40000000U:0U)|(flags&0x20000U && !(flags&0x10000U)?0U:0x80000000U);
    const auto opened=filesystem_.open_host(utf16_to_utf8(path),access,3,0,1);
    require(!opened.error && bool(opened.file),sink_io_error(opened.error?opened.error:2));
    auto stream=std::make_shared<ByteStreamState>();stream->file=opened.file;stream->capabilities=4U|0x800U|(access&0x80000000U?1U:0U)|(access&0x40000000U?2U:0U);return stream;
};
const auto file_source_create=[&](const std::shared_ptr<ByteStreamState>& stream,std::uint64_t external=0,
                                  mf::SourceContainer expected=mf::SourceContainer::Any){
    std::shared_ptr<FileSourceState> file;
    if(external)file=external_stream_metadata(external,expected);
    else {
        require(!stream->closed,shutdown);require((stream->capabilities&5)==5,0xc00d36b2U);
        file=std::make_shared<FileSourceState>();file->file=stream->file;
        // 子範圍 byte stream（MFCreateASFIndexerByteStream）的位置相對於其 base。
        require(stream->position<=UINT64_MAX-stream->base,0xc00d36c4U);file->base=stream->base+stream->position;
        const auto size=file->file->current_size();require(file->base<=size,0xc00d36c4U);
        const auto read=[&](std::uint64_t at,std::span<std::uint8_t> bytes){
            while(!bytes.empty()){const auto r=file->file->read(bytes,file->base+at);require(!r.error && r.bytes && r.bytes<=bytes.size(),sink_io_error(r.error?r.error:38));at+=r.bytes;bytes=bytes.subspan(r.bytes);}
        };
        // 開頭 16 bytes 足以辨認 ASF Header Object GUID；MP4 與 RIFF 只看前 8 bytes。
        std::array<std::uint8_t,16> head{};if(const auto available=size-file->base;available>=8)read(0,std::span<std::uint8_t>(head).first(available>=16?16:8));
        const auto container = mf::source_container(head);
        require(expected==mf::SourceContainer::Any || container==expected,0xc00d36f0U);
        file->container=container;
        if(container == mf::SourceContainer::Asf){try{file->asf=mf::read_asf_movie(size-file->base,read);}catch(const std::invalid_argument&){throw Failure{mf::asf_invalid_data};}}
        else if(container == mf::SourceContainer::Mp4){try{file->movie=mf::read_mp4_movie(size-file->base,read);}catch(const std::invalid_argument&){throw Failure{0xc00d36c4U};}}
        else if(container == mf::SourceContainer::Mp3){try{file->movie=mf::read_mp3_movie(size-file->base,read);}catch(const std::invalid_argument&){throw Failure{0xc00d36c4U};}}
        else {const auto parsed=parse_pcm_wave_stream(size-file->base,read);require(parsed.has_value(),0xc00d36c4U);file->wave=*parsed;}
    }
    if(file->movie){try{return movie_source_create(std::move(file),external);}catch(const std::invalid_argument&){throw Failure{0xc00d36c4U};}}
    if(file->asf)return asf_source_create(std::move(file),external);
    const auto p=make(mf::Source),type=make(mf::MediaType),descriptor=make(mf::Stream),presentation=make(mf::Presentation);
    auto source=object(p,mf::Source);source->file_source=std::move(file);source->parent=external;hold(external);source->children={presentation};const auto& format=source->file_source->wave.format;
    auto native=object(type,mf::MediaType);set(*native,mf::MF_MT_MAJOR_TYPE,valueguid(mf::MFMediaType_Audio));set(*native,mf::MF_MT_SUBTYPE,valueguid(format.floating?mf::ieee:mf::pcm));
    for(const auto& [key,value]:std::array<std::pair<Guid,std::uint32_t>,9>{{{mf::MF_MT_AUDIO_NUM_CHANNELS,format.channels},{mf::MF_MT_AUDIO_SAMPLES_PER_SECOND,format.rate},{mf::MF_MT_AUDIO_BLOCK_ALIGNMENT,format.align},{mf::MF_MT_AUDIO_BITS_PER_SAMPLE,format.bits},{mf::MF_MT_AUDIO_AVG_BYTES_PER_SECOND,format.rate*format.align},{mf::MF_MT_AUDIO_CHANNEL_MASK,format.channel_mask?format.channel_mask:format.channels==1?4U:format.channels==2?3U:0U},{mf::MF_MT_COMPRESSED,0},{mf::MF_MT_FIXED_SIZE_SAMPLES,1},{mf::MF_MT_SAMPLE_SIZE,format.align}}})set(*native,key,value32(value));
    auto sd=object(descriptor,mf::Stream);sd->children={type};sd->current_type=type;hold(type);
    auto pd=object(presentation,mf::Presentation);pd->children={descriptor};pd->selected={true};set(*pd,mf::MF_PD_DURATION,value64(source->file_source->wave.bytes/format.align*10000000U/format.rate));return p;
};
const auto source_from_byte_stream=[&](std::uint64_t pointer,mf::SourceContainer expected=mf::SourceContainer::Any){
    if(!bridge.objects.contains(pointer))return file_source_create({},pointer,expected);
    const auto own=object(pointer,mf::ByteStream);
    // 包裝客體 IStream 的 ByteStream 沒有宿主檔案；沿外部 ByteStream 路徑，經本物件的方法回呼客體讀取。
    if(own->byte_stream && own->byte_stream->guest_stream)return file_source_create({},pointer,expected);
    return file_source_create(own->byte_stream,0,expected);
};
// 遠端 URI 沿用 URLMon 與現有 IStream 包裝。網路存取及容器剖析放在同一個續行，回來時不重新請求。
const auto resolve_network_media=[&](std::uint64_t url,std::uint32_t flags,std::uint64_t progress){
    require(!(flags&0x20000U),0x80070005U);
    return service_callback::invoke<std::uint64_t>(this,threads_.current,state,memory,"mf-remote-media-url",byte_stream_begin,
        [this,url,flags,progress](GuestState& s,GuestMemory& m)->service_callback::Task<std::uint64_t>{
            GuestScratch scratch(*this,m,s);
            const auto target=scratch.allocate(8);
            if(!target)throw std::bad_alloc{};
            const std::uint8_t width=x86_?32:64;
            const auto call=[&](std::string_view dll,std::string_view name,std::initializer_list<std::uint64_t> values){
                return service_callback::call(resolve(dll,name).value,values);
            };
            m.store(GuestAddress{target},width,0);
            GuestByteStreamAccess::check(co_await call("urlmon.dll","URLOpenBlockingStreamW",{0,url,target,0,progress}));
            const auto stream=m.load(GuestAddress{target},width);
            if(!stream)throw Failure{0x80004005U};
            const auto release_stream=[&](std::uint64_t pointer){
                const auto table=m.load(GuestAddress{pointer},width);
                return service_callback::call(m.load(GuestAddress{table+2*(width/8U)},width),{pointer});
            };
            m.store(GuestAddress{target},width,0);
            const auto wrapped=co_await call("mfplat.dll","MFCreateMFByteStreamOnStream",{stream,target});
            (void)co_await release_stream(stream);
            GuestByteStreamAccess::check(wrapped);
            const auto bytes=m.load(GuestAddress{target},width);
            if(!bytes)throw Failure{0x80004005U};
            auto& handle=media_foundation_->objects.at(bytes).object->byte_stream;
            handle->capabilities=1U|4U|ByteStreamState::remote; // 唯讀、可定位，來源為遠端。
            if(!(flags&1U))co_return bytes;
            m.store(GuestAddress{target},width,0);
            const auto status=co_await call("applejuice-mf-source-host.dll","ResolvePluginByteStream",{bytes,MF_PLUGIN_CONTAINER_ANY,target});
            (void)co_await release_stream(bytes);
            GuestByteStreamAccess::check(status);
            co_return m.load(GuestAddress{target},width);
        });
};
const auto resolve_file_media=[&](std::uint64_t url,std::uint32_t flags){
    const auto stream=open_media_stream(url,flags);
    if(flags&1U)return file_source_create(stream);
    const auto pointer=make(mf::ByteStream);
    object(pointer,mf::ByteStream)->byte_stream=stream;
    return pointer;
};
const auto reader_create=[&](std::uint64_t source_pointer,std::uint64_t options){
    auto source=object(source_pointer,mf::Source);require(!source->closed,shutdown);
    // Reader 讀取單串流 PCM 與多串流 ASF（原生壓縮樣本）；MP4 由 Media Session 自行解多工與解碼。
    require(!source->file_source || !source->file_source->movie ||
            source->file_source->container==mf::SourceContainer::Mp3,0xc00d36c4U);
    // 先驗證選項，再建立持有來源的物件，錯誤不洩漏來源引用。
    std::shared_ptr<Object> attributes;if(options){attributes=entry(options).object;const auto cb=attributes->attributes.find(mf::MF_SOURCE_READER_ASYNC_CALLBACK);if(cb!=attributes->attributes.end())require(cb->second.type==13,type_error);}
    const auto p=make(mf::Reader);auto reader=object(p,mf::Reader);reader->parent=source_pointer;hold(source_pointer);
    if(source->file_source && source->file_source->asf){
        // 多串流來源：children 依串流索引保存各串流的目前輸出型別（初始為原生型別），選取狀態沿用來源的預設。
        const auto presentation=object(source->children.at(0),mf::Presentation);reader->selected=presentation->selected;asf_select(source->file_source,reader->selected);
        for(const auto descriptor:presentation->children){const auto type=object(descriptor,mf::Stream)->children.at(0);hold(type);reader->children.push_back(type);}
    }else {reader->selected={true};reader->current_type=source_type(source);hold(reader->current_type);}
    if(attributes){for(const auto& [key,value]:attributes->attributes)set(*reader,key,value);if(const auto cb=attributes->attributes.find(mf::MF_SOURCE_READER_ASYNC_CALLBACK);cb!=attributes->attributes.end()){reader->callback=cb->second.scalar;hold(reader->callback);}if(const auto disconnect=attributes->attributes.find(mf::MF_SOURCE_READER_DISCONNECT_MEDIASOURCE_ON_SHUTDOWN);disconnect!=attributes->attributes.end())reader->disconnect_source=disconnect->second.scalar!=0;}
    return p;
};
