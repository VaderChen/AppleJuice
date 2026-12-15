// ---- ASF 設定檔家族（IMFASFContentInfo／IMFASFProfile／IMFASFStreamConfig／IMFASFMutualExclusion）----
// 標頭的產生與解析共用 wmvcore 的 ASF 多工器（wm::AsfMuxer）與標頭解析（wm::parse_header）；媒體型別與 ASF 串流格式的互轉
// 共用 wm::stream_media 與 AM_MEDIA_TYPE 轉換（am_media／am_init），音訊與視訊型別與 ASF 媒體來源（asf_media_type）相同。
// 物件的存放：設定檔 children＝串流設定、media_streams＝互斥；串流設定 identifier＝串流編號、current_type＝媒體型別（自有複本）；
// 互斥 extended＝類型；payload 延伸、互斥記錄與內容資訊的標頭狀態放在 asf（AsfState）。
constexpr std::uint32_t asf_parse_progress=0x400d3a98U,asf_invalid_data_status=0xc00d3a9aU,asf_unsupported_stream=0xc00d3aa0U,
    asf_invalid_request=0xc00d36b2U,asf_invalid_stream=0xc00d36b3U,asf_not_implemented=0x80004001U;
constexpr std::size_t asf_header_limit=10U*1024U*1024U; // GenerateHeader 超過時回報 MF_E_ASF_INVALIDDATA；ParseHeader 也以此為上限
constexpr std::uint32_t asf_default_window=3000;       // MFASF_DEFAULT_BUFFER_WINDOW_MS
const Guid asf_min_packet=mf::guid(0x22587626,0x47de,0x4168,{0x87,0xf5,0xb5,0xaa,0x9b,0x12,0xa8,0xf0});   // MF_ASFPROFILE_MINPACKETSIZE
const Guid asf_max_packet=mf::guid(0x22587627,0x47de,0x4168,{0x87,0xf5,0xb5,0xaa,0x9b,0x12,0xa8,0xf0});   // MF_ASFPROFILE_MAXPACKETSIZE
const Guid asf_leaky_bucket=mf::guid(0xc69b5901,0xea1a,0x4c9b,{0xb6,0x92,0xe2,0xa0,0xd2,0x9a,0x8a,0xdd}); // MF_ASFSTREAMCONFIG_LEAKYBUCKET1
const Guid asf_stream_bitrate=mf::guid(0xa8e182ed,0xafc8,0x43d0,{0xb0,0xd1,0xf6,0x5b,0xad,0x9d,0xa5,0x58}); // MF_SD_ASF_STREAMBITRATES_BITRATE
// MF_PD_ASF_FILEPROPERTIES_*：b4 FILE_ID、b6 CREATION_TIME、b7 PACKETS、b8 PLAY_DURATION、b9 SEND_DURATION、ba PREROLL、bb FLAGS、
// bc MIN_PACKET_SIZE、bd MAX_PACKET_SIZE、be MAX_BITRATE。
const auto asf_file_key=[](std::uint32_t last){return mf::guid(0x3de64900U|last,0xd76d,0x4e66,{0x9e,0xc9,0x78,0x12,0x0f,0xb4,0xc7,0xe3});};
const Guid asf_data_start=mf::guid(0xe7d5b3e7,0x1f29,0x45d3,{0x88,0x22,0x3e,0x78,0xfa,0xe2,0x72,0xed});  // MF_PD_ASF_DATA_START_OFFSET
const Guid asf_data_length=mf::guid(0xe7d5b3e8,0x1f29,0x45d3,{0x88,0x22,0x3e,0x78,0xfa,0xe2,0x72,0xed}); // MF_PD_ASF_DATA_LENGTH
// 互斥類型：MFASFMutexType_Language／Bitrate／Presentation／Unknown 與檔案中的 ASF_Mutex_Language／Bitrate／Unknown。
// 對應不到的類型（例如 Presentation 或自訂 GUID）原樣寫入與讀回。
const auto asf_mf_mutex=[](std::uint32_t n){return mf::guid(0x72178c2bU+n,0xe45b,0x11d5,{0xbc,0x2a,0x00,0xb0,0xd0,0xf3,0xf4,0xab});};
const auto asf_file_mutex=[](std::uint32_t n){return mf::guid(0xd6e22a00U+n,0x35da,0x11d1,{0x90,0x34,0x00,0xa0,0xc9,0x03,0x49,0xbe});};
const auto asf_mutex_to_file=[&](const Guid& type){
    if(type==asf_mf_mutex(0))return asf_file_mutex(0);
    if(type==asf_mf_mutex(1))return asf_file_mutex(1);
    if(type==asf_mf_mutex(3))return asf_file_mutex(2);
    return type;};
const auto asf_mutex_from_file=[&](const Guid& type){
    if(type==asf_file_mutex(0))return asf_mf_mutex(0);
    if(type==asf_file_mutex(1))return asf_mf_mutex(1);
    if(type==asf_file_mutex(2))return asf_mf_mutex(3);
    return type;};
// 非影音的主類型：MFMediaType_Script／Image／FileTransfer 與 WM_MEDIA_TYPE 的 WMMEDIATYPE_*（ASF 串流格式轉換使用後者）。
const std::array<std::pair<Guid,Guid>,3> asf_majors{{
    {mf::guid(0x72178c22,0xe45b,0x11d5,{0xbc,0x2a,0x00,0xb0,0xd0,0xf3,0xf4,0xab}),wm::stream_media::media_script},
    {mf::guid(0x72178c23,0xe45b,0x11d5,{0xbc,0x2a,0x00,0xb0,0xd0,0xf3,0xf4,0xab}),wm::stream_media::media_image},
    {mf::guid(0x72178c26,0xe45b,0x11d5,{0xbc,0x2a,0x00,0xb0,0xd0,0xf3,0xf4,0xab}),wm::stream_media::media_file_transfer}}};
const auto asf_major_to_mf=[&](const Guid& major){for(const auto& [mf_major,wm_major]:asf_majors)if(major==wm_major)return mf_major;return major;};
const auto asf_major_to_wm=[&](const Guid& major){for(const auto& [mf_major,wm_major]:asf_majors)if(major==mf_major)return wm_major;return major;};
const auto asf_le32=[](std::span<const std::uint8_t> bytes,std::size_t at){
    std::uint32_t value=0;for(unsigned n=0;n<4;++n)value|=std::uint32_t{bytes[at+n]}<<(8*n);return value;};
const auto asf_state=[](Object& item)->AsfState&{if(!item.asf)item.asf=std::make_shared<AsfState>();return *item.asf;};
// 建立新物件後在例外時放開，避免半成品留在物件表。
const auto asf_guard=[&](std::uint64_t p,auto&& fill){try{fill();}catch(...){release(p);throw;}return p;};
const auto asf_bucket=[](std::uint32_t bitrate,std::uint32_t window){
    Value value;value.type=0x1011;value.blob.resize(8);
    for(unsigned n=0;n<4;++n){value.blob[n]=static_cast<std::uint8_t>(bitrate>>(8*n));value.blob[4+n]=static_cast<std::uint8_t>(window>>(8*n));}
    return value;};

const auto asf_clone_stream=[&](const Object& from){
    const auto p=make(mf::AsfStreamConfig);
    return asf_guard(p,[&]{
        auto to=object(p,mf::AsfStreamConfig);
        for(const auto& [key,value]:from.attributes)set(*to,key,value);
        to->identifier=from.identifier;if(from.current_type)to->current_type=copy_media_type(from.current_type);
        if(from.asf)asf_state(*to).extensions=from.asf->extensions;});};
const auto asf_clone_mutex=[&](const Object& from){
    const auto p=make(mf::AsfMutex);auto to=object(p,mf::AsfMutex);
    to->extended=from.extended;if(from.asf)asf_state(*to).records=from.asf->records;return p;};
const auto asf_clone_profile=[&](const Object& from){
    const auto p=make(mf::AsfProfile);
    return asf_guard(p,[&]{
        auto to=object(p,mf::AsfProfile);
        for(const auto& [key,value]:from.attributes)set(*to,key,value);
        for(const auto stream:from.children)to->children.push_back(asf_clone_stream(*object(stream,mf::AsfStreamConfig)));
        for(const auto mutex:from.media_streams)to->media_streams.push_back(asf_clone_mutex(*object(mutex,mf::AsfMutex)));});};

// 串流設定的位元率與緩衝時間：MF_ASFSTREAMCONFIG_LEAKYBUCKET1（兩個 DWORD：bps、毫秒），沒有時取媒體型別的平均位元率
// （音訊為每秒位元組數乘 8）與預設 3000 毫秒。標頭產生與串流選擇器的頻寬階段共用。
const auto asf_stream_rate=[&](const Object& config)->std::pair<std::uint32_t,std::uint32_t>{
    const auto bucket=attribute_blob(config,asf_leaky_bucket);
    if(bucket.size()>=8)return {asf_le32(bucket,0),asf_le32(bucket,4)};
    if(!config.current_type)return {0,asf_default_window};
    const auto type=object(config.current_type,mf::MediaType);
    const auto bytes=attribute_scalar(*type,mf::MF_MT_AUDIO_AVG_BYTES_PER_SECOND);
    const auto bitrate=bytes?bytes*8U:attribute_scalar(*type,mf::MF_MT_AVG_BITRATE);
    return {static_cast<std::uint32_t>(std::min<std::uint64_t>(bitrate,UINT32_MAX)),asf_default_window};};
// 串流設定 → ASF 串流（Stream Properties 的類型與 Type-Specific Data）。
const auto asf_mux_stream=[&](const Object& config){
    require(config.identifier>=1 && config.identifier<=127,asf_invalid_stream);require(config.current_type!=0,asf_invalid_request);
    const auto type=object(config.current_type,mf::MediaType);
    wm::StreamSettings settings;settings.number=static_cast<std::uint16_t>(config.identifier);
    settings.type=am_media(*type);settings.type.major=asf_major_to_wm(settings.type.major);settings.major=settings.type.major;
    std::tie(settings.bitrate,settings.buffer_window)=asf_stream_rate(config);
    auto stream=wm::stream_media::mux_stream(settings);require(stream.has_value(),asf_unsupported_stream);
    return std::move(*stream);};
// 設定檔 → 標頭（Header Object 接續 Data Object 開頭 50 位元組）。封包大小取 MF_ASFPROFILE_MAXPACKETSIZE（其次 MIN），
// Preroll 取設定檔的 MF_PD_ASF_FILEPROPERTIES_PREROLL（毫秒），沒有時取各串流緩衝時間的最大值，與 WM 寫入器相同。
// 互斥的每筆記錄都只有一個串流時寫成 Mutual Exclusion，否則寫成 Group Mutual Exclusion。
// 限制：串流設定的 payload 延伸不寫入標頭（WM 寫入器也不寫），重新解析後不會出現。
// 內容資訊的設定檔 → 多工器與標頭內容（互斥）：標頭產生與 IMFASFMultiplexer 共用，File ID 在內容資訊中保持不變。
const auto asf_muxer_for=[&](Object& info)->std::pair<std::shared_ptr<wm::AsfMuxer>,wm::MuxContent>{
    require(info.result_object!=0,asf_invalid_request);
    const auto profile=object(info.result_object,mf::AsfProfile);require(!profile->children.empty(),asf_invalid_request);
    std::vector<wm::MuxStream> streams;std::uint32_t window=0;
    for(const auto stream:profile->children){
        auto item=asf_mux_stream(*object(stream,mf::AsfStreamConfig));
        for(const auto& other:streams)require(other.number!=item.number,asf_invalid_stream);
        window=std::max(window,item.buffer_window);streams.push_back(std::move(item));
    }
    wm::MuxContent content;
    for(const auto mutex_pointer:profile->media_streams){
        const auto mutex=object(mutex_pointer,mf::AsfMutex);if(!mutex->asf)continue;
        std::vector<std::vector<std::uint16_t>> records;bool flat=true;
        for(const auto& record:mutex->asf->records)if(!record.empty()){records.push_back(record);flat=flat && record.size()==1;}
        if(records.empty())continue;
        const auto type=asf_mutex_to_file(mutex->extended);
        if(flat){wm::Exclusion e;e.type=type;for(const auto& record:records)e.streams.push_back(record[0]);content.exclusions.push_back(std::move(e));}
        else content.groups.push_back({type,std::move(records)});
    }
    auto packet=static_cast<std::uint32_t>(attribute_scalar(*profile,asf_max_packet));
    if(!packet)packet=static_cast<std::uint32_t>(attribute_scalar(*profile,asf_min_packet));
    if(!packet)packet=wm::stream_media::default_packet_size;
    const auto preroll=attribute_scalar(*profile,asf_file_key(0xba),window);
    auto& state=asf_state(info);
    if(!state.file_id_set){state.file_id=wm::stream_media::random_file_id();state.file_id_set=true;}
    std::shared_ptr<wm::AsfMuxer> muxer;
    try{muxer=std::make_shared<wm::AsfMuxer>(std::move(streams),packet,preroll,state.file_id,runtime_.system_filetime());}
    catch(const std::exception&){throw Failure{asf_invalid_data_status};}
    return {std::move(muxer),std::move(content)};};
// 標頭（Header Object 接續 Data Object 開頭）：多工器 End 之後是含封包數與播放長度的最終標頭，否則由設定檔產生廣播標頭。
const auto asf_generate_header=[&](Object& info){
    auto& state=asf_state(info);if(!state.final_header.empty())return state.final_header;
    auto [muxer,content]=asf_muxer_for(info);std::vector<std::uint8_t> header;
    try{header=muxer->header(content,false,0);}catch(const std::exception&){throw Failure{asf_invalid_data_status};}
    require(header.size()<=asf_header_limit,asf_invalid_data_status);
    return header;};
// 解析後的標頭 → 設定檔。音訊與視訊沿用 ASF 媒體來源的型別（MF 的 subtype 與屬性），其他串流以 WM_MEDIA_TYPE 轉換。
const auto asf_profile_from_header=[&](const wm::Header& header,std::span<const std::uint8_t> bytes){
    std::shared_ptr<mf::AsfMovie> movie;
    try{movie=mf::parse_asf_header(bytes,header.file_size);}catch(const std::exception&){}
    const auto p=make(mf::AsfProfile);
    return asf_guard(p,[&]{
        auto profile=object(p,mf::AsfProfile);
        if(header.min_packet)set(*profile,asf_min_packet,value32(header.min_packet));
        if(header.max_packet)set(*profile,asf_max_packet,value32(header.max_packet));
        if(header.file_properties)set(*profile,asf_file_key(0xba),value64(header.preroll));
        for(const auto& stream:header.streams){
            const auto config=make(mf::AsfStreamConfig);profile->children.push_back(config);
            auto c=object(config,mf::AsfStreamConfig);c->identifier=stream.number;
            const mf::AsfStream* native=nullptr;
            if(movie)for(const auto& item:movie->streams)if(item.number==stream.number)native=&item;
            if(native)c->current_type=asf_media_type(*native);
            else{
                wm::MediaType type;
                try{type=wm::stream_media::compressed_type(stream);}catch(const std::exception&){throw Failure{asf_invalid_data_status};}
                c->current_type=make(mf::MediaType);
                am_init(*object(c->current_type,mf::MediaType),asf_major_to_mf(type.major),type.subtype,type.format_type,type.fixed,type.temporal,type.sample_size,type.format);
            }
            set(*c,asf_leaky_bucket,asf_bucket(stream.bitrate,stream.buffer_window));
            if(!stream.extensions.empty())asf_state(*c).extensions=stream.extensions;
        }
        const auto add_mutex=[&](const Guid& type,std::vector<std::vector<std::uint16_t>> records){
            const auto mutex=make(mf::AsfMutex);profile->media_streams.push_back(mutex);
            auto m=object(mutex,mf::AsfMutex);m->extended=asf_mutex_from_file(type);asf_state(*m).records=std::move(records);};
        for(const auto& e:header.exclusions){
            std::vector<std::vector<std::uint16_t>> records;for(const auto stream:e.streams)records.push_back({stream});
            add_mutex(e.type,std::move(records));
        }
        for(const auto& g:header.groups)add_mutex(g.type,g.records);});};
// 設定檔（與內容資訊解析出的檔案屬性）→ 簡報描述：每個串流一個描述（識別碼＝串流編號、媒體型別為複本）。
// 設定檔的屬性複製到簡報描述；解析過標頭時再加上 MF_PD_ASF_FILEPROPERTIES_*、資料區位置與 MF_PD_DURATION。
const auto asf_presentation=[&](const Object& profile,const AsfState* parsed){
    const auto p=make(mf::Presentation);
    return asf_guard(p,[&]{
        auto pd=object(p,mf::Presentation);
        for(const auto& [key,value]:profile.attributes)set(*pd,key,value);
        for(const auto stream:profile.children){
            const auto config=object(stream,mf::AsfStreamConfig);require(config->current_type!=0,asf_invalid_request);
            const auto descriptor=make(mf::Stream);pd->children.push_back(descriptor);pd->selected.push_back(true);
            auto sd=object(descriptor,mf::Stream);sd->identifier=config->identifier;
            const auto type=copy_media_type(config->current_type);sd->children={type};sd->current_type=type;hold(type);
            const auto bucket=attribute_blob(*config,asf_leaky_bucket);
            if(bucket.size()>=8)set(*sd,asf_stream_bitrate,value32(asf_le32(bucket,0)));
        }
        if(!parsed || !parsed->parsed || !parsed->parsed->file_properties)return;
        const auto& h=*parsed->parsed;
        set(*pd,asf_file_key(0xb4),valueguid(h.file_id));
        {Value creation;creation.type=0x1011;for(unsigned n=0;n<8;++n)creation.blob.push_back(static_cast<std::uint8_t>(h.creation>>(8*n)));set(*pd,asf_file_key(0xb6),std::move(creation));}
        set(*pd,asf_file_key(0xb7),value32(static_cast<std::uint32_t>(std::min<std::uint64_t>(h.packet_count,UINT32_MAX))));
        set(*pd,asf_file_key(0xb8),value64(h.play_duration));set(*pd,asf_file_key(0xb9),value64(h.send_duration));
        set(*pd,asf_file_key(0xba),value64(h.preroll));set(*pd,asf_file_key(0xbb),value32(h.flags));
        set(*pd,asf_file_key(0xbc),value32(h.min_packet));set(*pd,asf_file_key(0xbd),value32(h.max_packet));
        set(*pd,asf_file_key(0xbe),value32(h.max_bitrate));
        set(*pd,asf_data_start,value64(parsed->header_size+50U));
        if(parsed->data_length)set(*pd,asf_data_length,value64(*parsed->data_length));
        // 廣播（位元 0）檔案的 Play Duration 無效；其餘為 Play Duration 減 Preroll（毫秒換成 100 ns）。
        const auto preroll=h.preroll<=UINT64_MAX/10000U?h.preroll*10000U:UINT64_MAX;
        if(!(h.flags&1U) && h.play_duration>preroll)set(*pd,mf::MF_PD_DURATION,value64(h.play_duration-preroll));});};
// 簡報描述 → 設定檔：串流描述的識別碼必須是 ASF 串流編號（1～127），媒體型別取目前型別（沒有時取第一個）。
const auto asf_profile_from_presentation=[&](const Object& pd){
    const auto p=make(mf::AsfProfile);
    return asf_guard(p,[&]{
        auto profile=object(p,mf::AsfProfile);
        for(const auto& [key,value]:pd.attributes)set(*profile,key,value);
        for(const auto descriptor:pd.children){
            const auto sd=object(descriptor,mf::Stream);
            require(sd->identifier>=1 && sd->identifier<=127,asf_invalid_stream);
            for(const auto existing:profile->children)require(object(existing,mf::AsfStreamConfig)->identifier!=sd->identifier,asf_invalid_stream);
            const auto source=sd->current_type?sd->current_type:sd->children.empty()?0:sd->children.front();
            require(source!=0,asf_invalid_request);
            const auto config=make(mf::AsfStreamConfig);profile->children.push_back(config);
            auto c=object(config,mf::AsfStreamConfig);c->identifier=sd->identifier;c->current_type=copy_media_type(source);
            if(const auto bitrate=attribute_scalar(*sd,asf_stream_bitrate))set(*c,asf_leaky_bucket,asf_bucket(static_cast<std::uint32_t>(bitrate),asf_default_window));
        }});};
// 內容資訊的標頭片段：ParseHeader 依檔案位置填入；Header Object 收齊後解析並建立設定檔，Data Object 開頭也收齊時記下資料區大小。
const auto asf_parse_header=[&](Object& info,std::span<const std::uint8_t> bytes,std::uint64_t offset)->std::uint32_t{
    auto& state=asf_state(info);
    if(offset==0){
        require(bytes.size()>=30,small);
        require(std::equal(mf::asf_detail::header_object.begin(),mf::asf_detail::header_object.end(),bytes.begin()),asf_invalid_data_status);
        std::uint64_t size=0;for(unsigned n=0;n<8;++n)size|=std::uint64_t{bytes[16+n]}<<(8*n);
        require(size>=30 && size<=asf_header_limit,asf_invalid_data_status);
        state.header.assign(static_cast<std::size_t>(size)+50U,0);state.filled.assign(state.header.size(),false);
        state.header_size=size;state.filled_count=0;state.parsed.reset();state.data_length.reset();state.final_header.clear();
    }
    // 多工器 End 寫回的標頭不經由此緩衝區，之後的續傳必須從開頭重新解析。
    require(state.header_size!=0 && state.header.size()==state.header_size+50U && state.filled.size()==state.header.size(),asf_invalid_request);
    const auto total=state.header.size();
    if(offset<total){
        const auto count=static_cast<std::size_t>(std::min<std::uint64_t>(bytes.size(),total-offset));
        for(std::size_t n=0;n<count;++n){
            const auto at=static_cast<std::size_t>(offset)+n;state.header[at]=bytes[n];
            if(!state.filled[at]){state.filled[at]=true;++state.filled_count;}
        }
    }
    const auto header_ready=std::all_of(state.filled.begin(),state.filled.begin()+static_cast<std::ptrdiff_t>(state.header_size),[](bool f){return f;});
    if(!header_ready)return asf_parse_progress;
    if(!state.parsed){
        std::span<const std::uint8_t> object_bytes(state.header.data(),static_cast<std::size_t>(state.header_size));
        std::shared_ptr<const wm::Header> parsed;
        try{parsed=std::make_shared<const wm::Header>(wm::parse_header(object_bytes));}catch(const std::exception&){throw Failure{asf_invalid_data_status};}
        const auto profile=asf_profile_from_header(*parsed,object_bytes);
        release(info.result_object);info.result_object=profile;
        state.parsed=std::move(parsed);state.parsed_bytes.assign(object_bytes.begin(),object_bytes.end());
        if(state.parsed->file_properties){state.file_id=state.parsed->file_id;state.file_id_set=true;}
    }
    if(!state.data_length && state.filled_count==total){
        const std::span<const std::uint8_t> data(state.header.data()+state.header_size,50);
        if(std::equal(mf::asf_detail::data_object.begin(),mf::asf_detail::data_object.end(),data.begin())){
            std::uint64_t size=0;for(unsigned n=0;n<8;++n)size|=std::uint64_t{data[16+n]}<<(8*n);
            if(size>=50)state.data_length=size-50U;
        }
    }
    return 0;};
// 分割器的串流描述：取內容資訊解析過的 Header Object，沒有時由其設定檔產生。分割器以固定封包大小切割資料，
// 最小與最大封包大小不同（可變大小封包）時回報 MF_E_UNEXPECTED。所有串流（含非影音）都交給解多工。
const auto asf_split_movie=[&](Object& info){
    auto& asf=asf_state(info);std::vector<std::uint8_t> bytes=asf.parsed_bytes;
    if(bytes.empty()){bytes=asf_generate_header(info);bytes.resize(bytes.size()-50U);}
    wm::Header header;
    try{header=wm::parse_header(bytes);}catch(const std::exception&){throw Failure{asf_invalid_data_status};}
    require(header.file_properties,asf_invalid_data_status);
    require(header.min_packet==header.max_packet && header.max_packet>=24U && header.max_packet<=0x10000U,0x8000ffffU);
    auto movie=std::make_shared<mf::AsfMovie>();
    movie->packet_size=header.max_packet;movie->preroll=header.preroll;movie->flags=header.flags;movie->max_bitrate=header.max_bitrate;
    movie->play_duration=header.play_duration;movie->packet_count=header.packet_count;
    for(const auto& stream:header.streams)if(stream.number>=1 && stream.number<=127){mf::AsfStream item;item.number=static_cast<std::uint8_t>(stream.number);movie->streams.push_back(item);}
    return std::shared_ptr<const mf::AsfMovie>(std::move(movie));};
// 串流選擇器：互斥記錄中出現的串流合併成同一個輸出（輸出依串流在設定檔中的順序）；每個輸出預設傳遞全部資料。
// 頻寬階段由位元率互斥（MFASFMutexType_Bitrate）產生：第 i 階段在每個位元率互斥選第 i 筆記錄（不足時取最後一筆），
// 該互斥其他記錄的串流不選取，不在位元率互斥中的串流全部選取；階段依總位元率由低到高排列並去除重複。
const auto asf_selector_create=[&](const Object& profile){
    const auto p=make(mf::AsfSelector);
    return asf_guard(p,[&]{
        auto selector=object(p,mf::AsfSelector);auto& asf=asf_state(*selector);
        for(const auto stream:profile.children){
            const auto config=object(stream,mf::AsfStreamConfig);
            asf.streams.push_back(static_cast<std::uint16_t>(config->identifier));asf.bitrates.push_back(asf_stream_rate(*config).first);
        }
        for(const auto mutex:profile.media_streams)selector->media_streams.push_back(asf_clone_mutex(*object(mutex,mf::AsfMutex)));
        const auto count=asf.streams.size();
        const auto index_of=[&](std::uint16_t number){return static_cast<std::size_t>(std::find(asf.streams.begin(),asf.streams.end(),number)-asf.streams.begin());};
        std::vector<std::size_t> parent(count);for(std::size_t n=0;n<count;++n)parent[n]=n;
        const auto root=[&](std::size_t n){while(parent[n]!=n)n=parent[n]=parent[parent[n]];return n;};
        const auto records=[&](std::size_t m)->const std::vector<std::vector<std::uint16_t>>&{
            static const std::vector<std::vector<std::uint16_t>> none;const auto mutex=object(selector->media_streams[m],mf::AsfMutex);
            return mutex->asf?mutex->asf->records:none;};
        for(std::size_t m=0;m<selector->media_streams.size();++m){
            std::size_t first=count;
            for(const auto& record:records(m))for(const auto number:record){
                const auto n=index_of(number);if(n==count)continue;
                if(first==count)first=n;else parent[root(n)]=root(first);
            }
        }
        std::vector<std::size_t> output_of(count,SIZE_MAX);
        for(std::size_t n=0;n<count;++n){
            const auto r=root(n);
            if(output_of[r]==SIZE_MAX){output_of[r]=asf.outputs.size();asf.outputs.emplace_back();}
            output_of[n]=output_of[r];asf.outputs[output_of[n]].push_back(asf.streams[n]);
        }
        asf.overrides.assign(asf.outputs.size(),2U);asf.output_mutexes.resize(asf.outputs.size());
        for(std::size_t o=0;o<asf.outputs.size();++o)for(std::size_t m=0;m<selector->media_streams.size();++m){
            bool uses=false;
            for(const auto& record:records(m))for(const auto number:record)uses=uses || std::find(asf.outputs[o].begin(),asf.outputs[o].end(),number)!=asf.outputs[o].end();
            if(uses)asf.output_mutexes[o].push_back(m);
        }
        std::vector<std::size_t> bitrate_mutexes;std::size_t depth=1;
        for(std::size_t m=0;m<selector->media_streams.size();++m)
            if(object(selector->media_streams[m],mf::AsfMutex)->extended==asf_mf_mutex(1) && !records(m).empty()){bitrate_mutexes.push_back(m);depth=std::max(depth,records(m).size());}
        for(std::size_t step=0;step<depth;++step){
            std::vector<std::uint32_t> status(count,2U);
            for(const auto m:bitrate_mutexes){
                const auto& list=records(m);const auto& chosen=list[std::min(step,list.size()-1)];
                for(const auto& record:list)for(const auto number:record)if(const auto n=index_of(number);n<count)status[n]=0;
                for(const auto number:chosen)if(const auto n=index_of(number);n<count)status[n]=2U;
            }
            std::uint64_t total=0;for(std::size_t n=0;n<count;++n)if(status[n])total+=asf.bitrates[n];
            asf.steps.emplace_back(static_cast<std::uint32_t>(std::min<std::uint64_t>(total,UINT32_MAX)),std::move(status));
        }
        std::stable_sort(asf.steps.begin(),asf.steps.end(),[](const auto& a,const auto& b){return a.first<b.first;});
        asf.steps.erase(std::unique(asf.steps.begin(),asf.steps.end()),asf.steps.end());});};
// ASF 索引物件：Simple Index（每個視訊串流一個，依標頭順序；項目是封包編號）與 Index Object（項目是資料區內的位元組位移，
// 分成多個區塊）。回傳串流 → 間隔（100 奈秒）與各時間點在資料區中的位元組位移；其他物件（Media Object Index 等）略過。
constexpr auto asf_index_object=mf::asf_detail::id(0xd6e229d3,0x35da,0x11d1,{0x90,0x34,0x00,0xa0,0xc9,0x03,0x49,0xbe});
const auto asf_parse_index=[&](std::span<const std::uint8_t> bytes,const std::vector<std::uint16_t>& video,std::uint32_t packet_size){
    std::map<std::uint16_t,std::pair<std::uint64_t,std::vector<std::uint64_t>>> result;
    const auto le=[](std::span<const std::uint8_t> b,std::size_t at,unsigned width){std::uint64_t v=0;for(unsigned n=0;n<width;++n)v|=std::uint64_t{b[at+n]}<<(8*n);return v;};
    std::size_t at=0,simple=0;
    while(bytes.size()-at>=24){
        const auto size=le(bytes,at+16,8);if(size<24 || size>bytes.size()-at)break;
        const auto body=bytes.subspan(at+24,static_cast<std::size_t>(size-24));
        if(mf::asf_detail::is(bytes,at,mf::asf_detail::simple_index_object)){
            mf::AsfMovie scratch;
            try{mf::parse_asf_simple_index(body,scratch);}catch(const std::exception&){throw Failure{asf_invalid_data_status};}
            if(simple<video.size() && scratch.index_interval){
                auto& entry=result[video[simple]];entry.first=scratch.index_interval;entry.second.clear();
                for(const auto packet:scratch.index)entry.second.push_back(std::uint64_t{packet}*packet_size);
            }
            ++simple;
        }else if(mf::asf_detail::is(bytes,at,asf_index_object)){
            require(body.size()>=10,asf_invalid_data_status);
            const auto interval=le(body,0,4)*10000U;const auto specifiers=static_cast<std::size_t>(le(body,4,2));const auto blocks=le(body,6,4);
            require(interval!=0 && specifiers!=0 && body.size()-10>=specifiers*4,asf_invalid_data_status);
            std::vector<std::uint16_t> numbers;for(std::size_t n=0;n<specifiers;++n)numbers.push_back(static_cast<std::uint16_t>(le(body,10+n*4,2)));
            for(const auto number:numbers){result[number].first=interval;result[number].second.clear();}
            std::size_t cursor=10+specifiers*4;
            for(std::uint64_t block=0;block<blocks;++block){
                require(body.size()-cursor>=4+specifiers*8,asf_invalid_data_status);
                const auto entries=le(body,cursor,4);cursor+=4;std::vector<std::uint64_t> positions;
                for(std::size_t n=0;n<specifiers;++n){positions.push_back(le(body,cursor,8));cursor+=8;}
                require(entries<=(body.size()-cursor)/(specifiers*4),asf_invalid_data_status);
                for(std::uint64_t e=0;e<entries;++e)for(std::size_t n=0;n<specifiers;++n){
                    result[numbers[n]].second.push_back(positions[n]+le(body,cursor,4));cursor+=4;
                }
            }
        }
        at+=static_cast<std::size_t>(size);
    }
    return result;};
// 讀出客體或宿主 IMFByteStream 的全部內容（從開頭；索引串流一律經 vtable，宿主物件也走同一條路）。
const auto asf_stream_contents=[&](std::uint64_t stream){
    return service_callback::invoke<std::vector<std::uint8_t>>(this,threads_.current,state,memory,"mf-asf-index",byte_stream_begin,
        [this,stream](GuestState& s,GuestMemory& m)->service_callback::Task<std::vector<std::uint8_t>>{
            const auto scratch=allocate_heap(m,65568);if(!scratch)throw std::bad_alloc{};
            struct Scratch {WindowsServices& owner;GuestState& state;GuestMemory& memory;std::uint64_t pointer;~Scratch(){(void)owner.free_heap(memory,pointer,state);}} cleanup{*this,s,m,scratch};
            GuestByteStreamAccess access{m,stream,scratch,static_cast<std::uint8_t>(x86_?32:64)};
            const auto length=co_await access.position(4);if(length>64U*1024U*1024U)throw Failure{0x8007000eU};
            std::vector<std::uint8_t> bytes(static_cast<std::size_t>(length));if(!bytes.empty())(void)co_await access.read(0,bytes);co_return bytes;
        });};
// 內容資訊的資料區結束位置（索引開始處）：Data Object 大小已知時取它，否則由固定封包大小與封包數推算。
const auto asf_index_position=[&](Object& info)->std::uint64_t{
    auto& asf=asf_state(info);require(asf.parsed!=nullptr && asf.header_size!=0,not_initialized);
    if(asf.data_length)return asf.header_size+50U+*asf.data_length;
    const auto& header=*asf.parsed;require(header.file_properties && header.min_packet==header.max_packet && header.max_packet!=0,0xc00d3a99U);
    require(header.packet_count<=(UINT64_MAX-asf.header_size-50U)/header.max_packet,asf_invalid_data_status);
    return asf.header_size+50U+header.packet_count*header.max_packet;};
