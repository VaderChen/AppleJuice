// wmvcore.dll 的設定檔物件，由 windows_wmvcore.cpp 的 invoke_wmvcore 含入，沿用其區域輔助函式（done、arg、create、query、
// text_out、create_config…）：
// - IWMStreamConfig／2／3（基底）＋IWMMediaProps／IWMVideoMediaProps（基底＋指標寬；IWMVideoMediaProps 只對視訊串流提供）。
// - IWMMutualExclusion／2（含記錄）、IWMBandwidthSharing、IWMStreamPrioritization。
// - 可編輯的 IWMProfile／2／3：設定檔持有互斥群組、頻寬共享與串流優先順序物件本身（各一個參考，Get 方法傳回同一物件，之後的
//   修改會反映在設定檔；Remove 只放開設定檔的參考）。串流設定是複本：GetStream 傳回複本，修改後以 ReconfigStream 套用；
//   AddStream 複製新串流。移除串流時一併從互斥群組、頻寬共享與優先順序中移除該編號。
// - IWMProfileManager／2（基底）＋IWMProfileManagerLanguage（基底＋指標寬）：CreateEmptyProfile、SaveProfile／LoadProfileByData
//   （設定檔 XML 見 wm_profile.hpp）。系統設定檔屬於微軟內建資料，本引擎沒有安裝：GetSystemProfileCount 回 0、LoadSystemProfile
//   的任何索引都超出範圍、LoadProfileByID 回 NS_E_INVALIDPROFILE；系統設定檔只有英文（0x0409），SetUserLanguageID 只接受它。
// - IWMProfile3 的 Get／SetStorageFormat 依官方文件回 E_NOTIMPL；GetProfileID 對自訂設定檔回 GUID_NULL。

// 設定檔持有物件的宿主端 AddRef／Release。
const auto part_hold=[&](std::uint64_t object){
    if(const auto f=s.exclusions.find(object);f!=s.exclusions.end())++f->second.references;
    else if(const auto g=s.sharings.find(object);g!=s.sharings.end())++g->second.references;
    else if(const auto h=s.priorities.find(object);h!=s.priorities.end())++h->second.references;};
const auto part_release=[&](std::uint64_t object){
    const auto finish=[&](auto& table,auto found){if(!--found->second.references){table.erase(found);(void)free_heap(memory,object,state);}};
    if(const auto f=s.exclusions.find(object);f!=s.exclusions.end())finish(s.exclusions,f);
    else if(const auto g=s.sharings.find(object);g!=s.sharings.end())finish(s.sharings,g);
    else if(const auto h=s.priorities.find(object);h!=s.priorities.end())finish(s.priorities,h);};
// IWMStreamList（IWMMutualExclusion 與 IWMBandwidthSharing 的基底）：GetStreams 兩段式、AddStream／RemoveStream；其他方法回空值。
const auto stream_list=[&](std::vector<std::uint16_t>& streams)->std::optional<std::uint32_t>{
    if(name=="GetStreams"){
        if(!arg(2))return e_pointer;
        if(!arg(1)){store16(arg(2),streams.size());return 0U;}
        if(load16(arg(2))<streams.size()){store16(arg(2),streams.size());return asf_buffer_too_small;}
        for(std::size_t n=0;n<streams.size();++n)store16(arg(1)+n*2,streams[n]);store16(arg(2),streams.size());return 0U;
    }
    if(name=="AddStream"){
        const auto number=u16(1);if(number<1 || number>63 || std::find(streams.begin(),streams.end(),number)!=streams.end())return e_invalidarg;
        streams.push_back(number);return 0U;
    }
    if(name=="RemoveStream"){const auto at=std::find(streams.begin(),streams.end(),u16(1));if(at==streams.end())return e_invalidarg;streams.erase(at);return 0U;}
    return std::nullopt;};
// 設定檔（本引擎的 IWMProfile 或讀取器的 IWMProfile）→ 設定檔 XML 的資料模型。
const auto profile_settings=[&](const WmvcoreState::Profile& p){
    wm::ProfileSettings out;out.version=p.version;out.name=p.name;out.description=p.description;out.streams=p.streams;
    for(const auto object:p.exclusions)if(const auto f=s.exclusions.find(object);f!=s.exclusions.end())out.exclusions.push_back(f->second);
    for(const auto object:p.sharings)if(const auto f=s.sharings.find(object);f!=s.sharings.end())out.sharings.push_back(f->second);
    if(p.priority)if(const auto f=s.priorities.find(p.priority);f!=s.priorities.end())out.priorities=f->second.records;
    return out;};
const auto object_settings=[&](std::uint64_t object)->std::optional<wm::ProfileSettings>{
    if(const auto f=s.profiles.find(object);f!=s.profiles.end())return profile_settings(f->second);
    // 讀取器的 IWMProfile：物件基底＋一個指標寬，該位置的方法表為 internal-wm-reader-profile。
    if(object<unit)return std::nullopt;
    const auto r=s.readers.find(object-unit);
    if(r==s.readers.end() || memory.load(GuestAddress{object},bits)!=vtable("internal-wm-reader-profile") || !r->second->open())return std::nullopt;
    wm::ProfileSettings out;out.name=r->second->name;out.description=r->second->description;
    for(const auto& stream:r->second->header.streams)out.streams.push_back(stream_settings(*r->second,stream));
    for(const auto& group:r->second->header.exclusions){wm::ExclusionSettings e;e.type=group.type;e.streams=group.streams;out.exclusions.push_back(std::move(e));}
    return out;};
// 設定檔 XML 的資料模型 → 新的 IWMProfile（含互斥群組、頻寬共享與優先順序物件）。設定檔持有的物件加入後仍可修改，SetPriorityRecords
// 依官方文件也不檢查串流是否在設定檔中，所以 SaveProfile 可能寫出不在設定檔中的編號：這些編號在這裡略去，不讓整份設定檔失敗。
// 優先順序仍必須是必要串流在前、選用串流在後（與 SetPriorityRecords 的檢查相同）。
const auto create_profile=[&](wm::ProfileSettings settings,std::uint64_t out)->std::uint32_t{
    const auto known=[&](std::uint16_t n){return std::any_of(settings.streams.begin(),settings.streams.end(),[&](const wm::StreamSettings& st){return st.number==n;});};
    const auto keep_known=[&](std::vector<std::uint16_t>& streams){std::erase_if(streams,[&](std::uint16_t n){return !known(n);});};
    for(auto& e:settings.exclusions){keep_known(e.streams);for(auto& record:e.records)keep_known(record.second);}
    for(auto& b:settings.sharings)keep_known(b.streams);
    if(settings.priorities){
        std::erase_if(*settings.priorities,[&](const wm::PriorityRecord& r){return !known(r.stream);});
        bool optional=false;
        for(const auto& r:*settings.priorities){if(r.mandatory && optional)return ns_invalid_profile;optional=optional || !r.mandatory;}
    }
    WmvcoreState::Profile p;p.version=settings.version;p.name=settings.name;p.description=settings.description;p.streams=settings.streams;
    std::vector<std::uint64_t> made;
    const auto fail=[&]{for(const auto object:made)part_release(object);return e_outofmemory;};
    for(const auto& e:settings.exclusions){
        const auto object=create({"internal-wm-exclusion"},0);if(!object)return fail();
        WmvcoreState::Mutex x;static_cast<wm::ExclusionSettings&>(x)=e;s.exclusions.emplace(object,std::move(x));made.push_back(object);p.exclusions.push_back(object);
    }
    for(const auto& b:settings.sharings){
        const auto object=create({"internal-wm-bandwidth-sharing"},0);if(!object)return fail();
        WmvcoreState::Sharing x;static_cast<wm::SharingSettings&>(x)=b;s.sharings.emplace(object,std::move(x));made.push_back(object);p.sharings.push_back(object);
    }
    if(settings.priorities){
        const auto object=create({"internal-wm-prioritization"},0);if(!object)return fail();
        WmvcoreState::Priority x;x.records=*settings.priorities;s.priorities.emplace(object,std::move(x));made.push_back(object);p.priority=object;
    }
    const auto object=create({"internal-wm-profile"},0);if(!object)return fail();
    s.profiles.emplace(object,std::move(p));store_pointer(out,object);return 0;};

if(family=="internal-wm-stream-config" || family=="internal-wm-config-props"){
    const auto base=family=="internal-wm-stream-config"?arg(0):arg(0)-unit;
    const auto found=s.configs.find(base);if(found==s.configs.end())return done(name=="AddRef" || name=="Release"?0U:e_unexpected);
    auto& c=found->second;
    if(name=="QueryInterface"){
        if(c.major==media_video)
            return done(query({{{iid_unknown,iid_stream_config,iid_stream_config2,iid_stream_config3},base},{{iid_media_props,iid_video_media_props},base+unit}},c.references));
        return done(query({{{iid_unknown,iid_stream_config,iid_stream_config2,iid_stream_config3},base},{{iid_media_props},base+unit}},c.references));
    }
    if(name=="AddRef")return done(++c.references);
    if(name=="Release"){if(--c.references)return done(c.references);s.configs.erase(found);(void)free_heap(memory,base,state);return done(0);}
    if(family=="internal-wm-config-props"){
        if(name=="GetType"){if(!arg(1))return done(e_pointer);write_id(arg(1),c.type.major);return done(0);}
        if(name=="GetMediaType")return done(media_type_out(c.type,arg(1),arg(2)));
        if(name=="SetMediaType"){if(!arg(1))return done(e_pointer);auto type=read_media_type(arg(1));if(!type)return done(e_invalidarg);c.type=std::move(*type);c.major=c.type.major;return done(0);}
        // IWMVideoMediaProps：關鍵畫面最大間隔（100 奈秒）與品質（0～100）。
        if(name=="GetMaxKeyFrameSpacing"){if(!arg(1))return done(e_pointer);store64(arg(1),static_cast<std::uint64_t>(c.max_key_spacing));return done(0);}
        if(name=="SetMaxKeyFrameSpacing"){const auto value=static_cast<std::int64_t>(arg(1));if(value<0)return done(e_invalidarg);c.max_key_spacing=value;return done(0);}
        if(name=="GetQuality"){if(!arg(1))return done(e_pointer);store32(arg(1),c.quality);return done(0);}
        if(name=="SetQuality"){c.quality=std::min<std::uint32_t>(u32(1),100);return done(0);} // 官方文件：一律回 S_OK；超過 100 視為 100
        return done(e_notimpl);
    }
    if(name=="GetStreamType"){if(!arg(1))return done(e_pointer);write_id(arg(1),c.major);return done(0);}
    if(name=="GetStreamNumber"){if(!arg(1))return done(e_pointer);store16(arg(1),c.number);return done(0);}
    if(name=="SetStreamNumber"){if(u16(1)<1 || u16(1)>63)return done(e_invalidarg);c.number=u16(1);return done(0);}
    if(name=="GetStreamName")return done(text_out(c.name,arg(1),arg(2),true));
    if(name=="GetConnectionName")return done(text_out(c.connection,arg(1),arg(2),true));
    if(name=="SetStreamName" || name=="SetConnectionName"){
        if(!arg(1))return done(e_invalidarg);auto text=read_text(arg(1),32767);
        (name=="SetStreamName"?c.name:c.connection)=std::move(text);return done(0);
    }
    if(name=="GetBitrate"){if(!arg(1))return done(e_pointer);store32(arg(1),c.bitrate);return done(0);}
    if(name=="SetBitrate"){c.bitrate=u32(1);return done(0);}
    if(name=="GetBufferWindow"){if(!arg(1))return done(e_pointer);store32(arg(1),c.buffer_window);return done(0);}
    if(name=="SetBufferWindow"){c.buffer_window=u32(1);return done(0);}
    // IWMStreamConfig2：WMT_TRANSPORT_TYPE（0 不可靠、1 可靠）與資料單元延伸系統。
    if(name=="GetTransportType"){if(!arg(1))return done(e_pointer);store32(arg(1),c.transport);return done(0);}
    if(name=="SetTransportType"){if(u32(1)>1)return done(e_invalidarg);c.transport=u32(1);return done(0);}
    if(name=="AddDataUnitExtension"){
        // (GUID guidExtensionSystemID（值傳遞：x86 在堆疊、x64 為指向副本的指標）, WORD cbExtensionDataSize, BYTE* pbExtensionSystemInfo, DWORD cbExtensionSystemInfo)
        const auto info_size=u32(4);if((info_size && !arg(3)) || info_size>(1U<<20))return done(e_invalidarg);
        if(c.extensions.size()>=0xffff && std::none_of(c.extensions.begin(),c.extensions.end(),[&](const wm::DataUnitExtension& e){return e.system==read_id(arg(1));}))return done(e_invalidarg);
        wm::DataUnitExtension extension;extension.system=read_id(arg(1));extension.size=u16(2);extension.info.resize(info_size);
        if(info_size)memory.read(GuestAddress{arg(3)},extension.info);
        // 官方文件：相同的延伸系統 GUID 再加入時取代原本那一筆，不是錯誤。
        if(const auto same=std::find_if(c.extensions.begin(),c.extensions.end(),[&](const wm::DataUnitExtension& e){return e.system==extension.system;});same!=c.extensions.end())*same=std::move(extension);
        else c.extensions.push_back(std::move(extension));
        return done(0);
    }
    if(name=="GetDataUnitExtensionCount"){if(!arg(1))return done(e_pointer);store16(arg(1),c.extensions.size());return done(0);}
    if(name=="GetDataUnitExtension"){
        // (WORD wDataUnitExtensionNumber, GUID*, WORD* pcbExtensionDataSize, BYTE* pbExtensionSystemInfo, DWORD* pcbExtensionSystemInfo)：資訊兩段式。
        if(u16(1)>=c.extensions.size())return done(e_invalidarg);if(!arg(2) || !arg(3))return done(e_invalidarg);if(!arg(5))return done(e_pointer);
        const auto& extension=c.extensions[u16(1)];write_id(arg(2),extension.system);store16(arg(3),extension.size);
        if(arg(4) && load32(arg(5))<extension.info.size()){store32(arg(5),extension.info.size());return done(asf_buffer_too_small);}
        if(arg(4) && !extension.info.empty())memory.write(GuestAddress{arg(4)},extension.info);
        store32(arg(5),extension.info.size());return done(0);
    }
    if(name=="RemoveAllDataUnitExtensions"){c.extensions.clear();return done(0);}
    // IWMStreamConfig3：RFC 1766 語言字串（NULL 清除）。
    if(name=="GetLanguage")return done(text_out(c.language,arg(1),arg(2),true));
    if(name=="SetLanguage"){if(!arg(1)){c.language.clear();return done(0);}c.language=read_text(arg(1),32767);return done(0);}
    return done(e_notimpl);
}

if(family=="internal-wm-exclusion"){
    const auto found=s.exclusions.find(arg(0));if(found==s.exclusions.end())return done(name=="AddRef" || name=="Release"?0U:e_unexpected);
    auto& x=found->second;
    if(name=="QueryInterface")return done(query({{{iid_unknown,iid_stream_list,iid_mutual_exclusion,iid_mutual_exclusion2},arg(0)}},x.references));
    if(name=="AddRef")return done(++x.references);
    if(name=="Release"){if(--x.references)return done(x.references);const auto object=found->first;s.exclusions.erase(found);(void)free_heap(memory,object,state);return done(0);}
    if(const auto result=stream_list(x.streams))return done(*result);
    if(name=="GetType"){if(!arg(1))return done(e_pointer);write_id(arg(1),x.type);return done(0);}
    if(name=="SetType"){if(!arg(1))return done(e_pointer);x.type=read_id(arg(1));return done(0);}
    // IWMMutualExclusion2：群組名稱與記錄（每筆記錄有名稱與串流清單）。
    if(name=="GetName")return done(text_out(x.name,arg(1),arg(2),true));
    if(name=="SetName"){if(!arg(1))return done(e_invalidarg);x.name=read_text(arg(1),32767);return done(0);}
    if(name=="GetRecordCount"){if(!arg(1))return done(e_pointer);store16(arg(1),x.records.size());return done(0);}
    if(name=="AddRecord"){if(x.records.size()>=0xffff)return done(e_invalidarg);x.records.emplace_back();return done(0);}
    if(name=="RemoveRecord" || name=="GetRecordName" || name=="SetRecordName" || name=="GetStreamsForRecord" || name=="AddStreamForRecord" || name=="RemoveStreamForRecord"){
        if(u16(1)>=x.records.size())return done(e_invalidarg);
        auto& record=x.records[u16(1)];auto& streams=record.second;
        if(name=="RemoveRecord"){x.records.erase(x.records.begin()+u16(1));return done(0);}
        if(name=="GetRecordName")return done(text_out(record.first,arg(2),arg(3),true));
        if(name=="SetRecordName"){
            // 記錄名稱最多 256 個字元；空字串依官方文件回 S_OK 且不做任何事。
            if(!arg(2))return done(e_invalidarg);auto text=read_text(arg(2),257);if(text.size()>256)return done(e_invalidarg);
            if(!text.empty())record.first=std::move(text);return done(0);
        }
        if(name=="GetStreamsForRecord"){
            if(!arg(3))return done(e_invalidarg);
            if(!arg(2)){store16(arg(3),streams.size());return done(0);}
            if(load16(arg(3))<streams.size()){store16(arg(3),streams.size());return done(asf_buffer_too_small);}
            for(std::size_t n=0;n<streams.size();++n)store16(arg(2)+n*2,streams[n]);store16(arg(3),streams.size());return done(0);
        }
        const auto number=u16(2);const auto at=std::find(streams.begin(),streams.end(),number);
        if(name=="AddStreamForRecord"){if(number<1 || number>63 || at!=streams.end())return done(e_invalidarg);streams.push_back(number);return done(0);}
        if(at==streams.end())return done(e_invalidarg);streams.erase(at);return done(0);
    }
    return done(e_notimpl);
}

if(family=="internal-wm-bandwidth-sharing"){
    const auto found=s.sharings.find(arg(0));if(found==s.sharings.end())return done(name=="AddRef" || name=="Release"?0U:e_unexpected);
    auto& b=found->second;
    if(name=="QueryInterface")return done(query({{{iid_unknown,iid_stream_list,iid_bandwidth_sharing},arg(0)}},b.references));
    if(name=="AddRef")return done(++b.references);
    if(name=="Release"){if(--b.references)return done(b.references);const auto object=found->first;s.sharings.erase(found);(void)free_heap(memory,object,state);return done(0);}
    if(const auto result=stream_list(b.streams))return done(*result);
    if(name=="GetType"){if(!arg(1))return done(e_pointer);write_id(arg(1),b.type);return done(0);}
    if(name=="SetType"){
        // CLSID_WMBandwidthSharing_Exclusive（同時只有一條串流使用頻寬）或 CLSID_WMBandwidthSharing_Partial。
        if(!arg(1))return done(e_pointer);const auto type=read_id(arg(1));if(type!=sharing_exclusive && type!=sharing_partial)return done(e_invalidarg);
        b.type=type;return done(0);
    }
    if(name=="GetBandwidth"){if(!arg(1) || !arg(2))return done(e_pointer);store32(arg(1),b.bitrate);store32(arg(2),b.buffer_window);return done(0);}
    if(name=="SetBandwidth"){b.bitrate=u32(1);b.buffer_window=u32(2);return done(0);}
    return done(e_notimpl);
}

if(family=="internal-wm-prioritization"){
    const auto found=s.priorities.find(arg(0));if(found==s.priorities.end())return done(name=="AddRef" || name=="Release"?0U:e_unexpected);
    auto& p=found->second;
    if(name=="QueryInterface")return done(query({{{iid_unknown,iid_stream_prioritization},arg(0)}},p.references));
    if(name=="AddRef")return done(++p.references);
    if(name=="Release"){if(--p.references)return done(p.references);const auto object=found->first;s.priorities.erase(found);(void)free_heap(memory,object,state);return done(0);}
    // WM_STREAM_PRIORITY_RECORD（#pragma pack(2)）：WORD wStreamNumber、BOOL fMandatory，每筆 6 位元組。
    if(name=="GetPriorityRecords"){
        if(!arg(2))return done(e_invalidarg);
        if(!arg(1)){store16(arg(2),p.records.size());return done(0);}
        if(load16(arg(2))<p.records.size()){store16(arg(2),p.records.size());return done(asf_buffer_too_small);}
        for(std::size_t n=0;n<p.records.size();++n){store16(arg(1)+n*6,p.records[n].stream);store32(arg(1)+n*6+2,p.records[n].mandatory?1:0);}
        store16(arg(2),p.records.size());return done(0);
    }
    if(name=="SetPriorityRecords"){
        // 依優先順序排列（第一筆最高）；串流不得重複，必要串流必須排在選用串流之前。
        const auto count=u16(2);if(count && !arg(1))return done(e_invalidarg);
        std::vector<wm::PriorityRecord> records;bool optional=false;
        for(std::size_t n=0;n<count;++n){
            const wm::PriorityRecord record{static_cast<std::uint16_t>(load16(arg(1)+n*6)),load32(arg(1)+n*6+2)!=0};
            if(record.stream<1 || record.stream>63 || std::any_of(records.begin(),records.end(),[&](const wm::PriorityRecord& r){return r.stream==record.stream;}))return done(e_invalidarg);
            if(record.mandatory && optional)return done(e_invalidarg);
            optional=optional || !record.mandatory;records.push_back(record);
        }
        p.records=std::move(records);return done(0);
    }
    return done(e_notimpl);
}

if(family=="internal-wm-profile"){
    const auto found=s.profiles.find(arg(0));if(found==s.profiles.end())return done(name=="AddRef" || name=="Release"?0U:e_unexpected);
    auto& p=found->second;
    if(name=="QueryInterface")return done(query({{{iid_unknown,iid_profile,iid_profile2,iid_profile3},arg(0)}},p.references));
    if(name=="AddRef")return done(++p.references);
    if(name=="Release"){
        if(--p.references)return done(p.references);
        std::vector<std::uint64_t> parts=p.exclusions;parts.insert(parts.end(),p.sharings.begin(),p.sharings.end());if(p.priority)parts.push_back(p.priority);
        const auto object=found->first;s.profiles.erase(found);(void)free_heap(memory,object,state);
        for(const auto part:parts)part_release(part);
        return done(0);
    }
    const auto find_stream=[&](std::uint32_t number){return std::find_if(p.streams.begin(),p.streams.end(),[&](const wm::StreamSettings& st){return st.number==number;});};
    const auto in_profile=[&](const std::vector<std::uint16_t>& streams){return std::all_of(streams.begin(),streams.end(),[&](std::uint16_t n){return find_stream(n)!=p.streams.end();});};
    if(name=="GetVersion"){if(!arg(1))return done(e_invalidarg);store32(arg(1),p.version);return done(0);}
    if(name=="GetName" || name=="GetDescription")return done(text_out(name=="GetName"?p.name:p.description,arg(1),arg(2),false));
    if(name=="SetName" || name=="SetDescription"){
        // 名稱最多 256 個字元、描述最多 1024 個字元。
        if(!arg(1))return done(e_invalidarg);const std::size_t limit=name=="SetName"?256:1024;auto text=read_text(arg(1),limit+1);if(text.size()>limit)return done(e_invalidarg);
        (name=="SetName"?p.name:p.description)=std::move(text);return done(0);
    }
    if(name=="GetStreamCount"){if(!arg(1))return done(e_invalidarg);store32(arg(1),p.streams.size());return done(0);}
    if(name=="GetStream"){if(!arg(2))return done(e_invalidarg);store_pointer(arg(2),0);if(u32(1)>=p.streams.size())return done(e_invalidarg);return done(create_config(p.streams[u32(1)],arg(2)));}
    if(name=="GetStreamByNumber"){
        if(!arg(2))return done(e_invalidarg);store_pointer(arg(2),0);const auto at=find_stream(u16(1));if(at==p.streams.end())return done(ns_no_stream);
        return done(create_config(*at,arg(2)));
    }
    // 移除串流，並從互斥群組（含記錄）、頻寬共享與優先順序中移除該編號。
    const auto remove_number=[&](std::uint16_t number){
        p.streams.erase(find_stream(number));
        for(const auto object:p.exclusions)if(const auto f=s.exclusions.find(object);f!=s.exclusions.end()){std::erase(f->second.streams,number);for(auto& record:f->second.records)std::erase(record.second,number);}
        for(const auto object:p.sharings)if(const auto f=s.sharings.find(object);f!=s.sharings.end())std::erase(f->second.streams,number);
        if(p.priority)if(const auto f=s.priorities.find(p.priority);f!=s.priorities.end())std::erase_if(f->second.records,[&](const wm::PriorityRecord& r){return r.stream==number;});};
    if(name=="RemoveStreamByNumber"){if(find_stream(u16(1))==p.streams.end())return done(ns_no_stream);remove_number(u16(1));return done(0);}
    if(name=="RemoveStream"){
        if(!arg(1))return done(e_invalidarg);const auto config=s.configs.find(arg(1));if(config==s.configs.end())return done(e_invalidarg);
        const auto number=config->second.number;if(find_stream(number)==p.streams.end())return done(e_invalidarg);remove_number(number);return done(0);
    }
    if(name=="AddStream" || name=="ReconfigStream"){
        // AddStream 複製新的串流設定（編號不得已在設定檔中）；ReconfigStream 以設定取代同編號的既有串流（NULL 或無效設定回 NS_E_INVALID_STREAM）。
        const auto invalid_config=name=="AddStream"?e_invalidarg:ns_invalid_stream;
        if(!arg(1))return done(invalid_config);const auto config=s.configs.find(arg(1));if(config==s.configs.end())return done(invalid_config);
        const wm::StreamSettings& settings=config->second;const auto at=find_stream(settings.number);
        if(name=="AddStream"){if(settings.number<1 || settings.number>63 || at!=p.streams.end())return done(ns_invalid_stream);p.streams.push_back(settings);}
        else{if(at==p.streams.end())return done(ns_invalid_stream);*at=settings;}
        return done(0);
    }
    if(name=="CreateNewStream"){
        // (REFGUID guidStreamType, IWMStreamConfig**)：建立尚未加入設定檔的串流設定，編號取設定檔中未使用的最小編號（1～63）。
        // 除了內建的主要類型，官方文件也允許應用程式自訂主要類型的任意資料串流；只拒絕 GUID_NULL。
        if(!arg(2))return done(e_invalidarg);store_pointer(arg(2),0);if(!arg(1))return done(e_invalidarg);
        const auto major=read_id(arg(1));if(major==Id{})return done(e_invalidarg);
        std::uint16_t number=1;while(number<=63 && find_stream(number)!=p.streams.end())++number;if(number>63)return done(ns_invalid_stream);
        wm::StreamSettings settings;settings.major=major;settings.number=number;settings.type.major=major;
        return done(create_config(std::move(settings),arg(2)));
    }
    // 互斥群組、頻寬共享：清單中為物件本身。
    const auto get_part=[&](const std::vector<std::uint64_t>& parts)->std::uint32_t{
        if(!arg(2))return e_invalidarg;store_pointer(arg(2),0);if(u32(1)>=parts.size())return e_invalidarg;
        part_hold(parts[u32(1)]);store_pointer(arg(2),parts[u32(1)]);return 0;};
    const auto remove_part=[&](std::vector<std::uint64_t>& parts)->std::uint32_t{
        const auto object=arg(1);const auto at=std::find(parts.begin(),parts.end(),object);if(!object || at==parts.end())return e_invalidarg;
        parts.erase(at);part_release(object);return 0;};
    if(name=="GetMutualExclusionCount"){if(!arg(1))return done(e_invalidarg);store32(arg(1),p.exclusions.size());return done(0);}
    if(name=="GetMutualExclusion")return done(get_part(p.exclusions));
    if(name=="RemoveMutualExclusion")return done(remove_part(p.exclusions));
    if(name=="AddMutualExclusion"){
        // 設定檔只接受位元率互斥（CLSID_WMMUTEX_Bitrate）；群組中的串流都必須在設定檔中。
        if(!arg(1))return done(e_invalidarg);const auto x=s.exclusions.find(arg(1));
        if(x==s.exclusions.end() || std::find(p.exclusions.begin(),p.exclusions.end(),arg(1))!=p.exclusions.end() || x->second.type!=mutex_bitrate)return done(e_invalidarg);
        if(!in_profile(x->second.streams) || !std::all_of(x->second.records.begin(),x->second.records.end(),[&](const auto& record){return in_profile(record.second);}))return done(ns_invalid_stream);
        ++x->second.references;p.exclusions.push_back(arg(1));return done(0);
    }
    if(name=="CreateNewMutualExclusion"){
        if(!arg(1))return done(e_invalidarg);store_pointer(arg(1),0);const auto object=create({"internal-wm-exclusion"},0);if(!object)return done(e_outofmemory);
        s.exclusions.emplace(object,WmvcoreState::Mutex{});store_pointer(arg(1),object);return done(0);
    }
    if(name=="GetProfileID"){if(!arg(1))return done(e_pointer);write_id(arg(1),Id{});return done(0);} // 自訂設定檔：GUID_NULL
    if(name=="GetStorageFormat" || name=="SetStorageFormat")return done(e_notimpl);       // 官方文件：未實作
    if(name=="GetBandwidthSharingCount"){if(!arg(1))return done(e_invalidarg);store32(arg(1),p.sharings.size());return done(0);}
    if(name=="GetBandwidthSharing")return done(get_part(p.sharings));
    if(name=="RemoveBandwidthSharing")return done(remove_part(p.sharings));
    if(name=="AddBandwidthSharing"){
        if(!arg(1))return done(e_invalidarg);const auto b=s.sharings.find(arg(1));
        if(b==s.sharings.end() || std::find(p.sharings.begin(),p.sharings.end(),arg(1))!=p.sharings.end() ||
           (b->second.type!=sharing_exclusive && b->second.type!=sharing_partial))return done(e_invalidarg);
        if(b->second.streams.empty())return done(ns_no_stream);if(!in_profile(b->second.streams))return done(ns_invalid_stream);
        ++b->second.references;p.sharings.push_back(arg(1));return done(0);
    }
    if(name=="CreateNewBandwidthSharing"){
        if(!arg(1))return done(e_invalidarg);store_pointer(arg(1),0);const auto object=create({"internal-wm-bandwidth-sharing"},0);if(!object)return done(e_outofmemory);
        s.sharings.emplace(object,WmvcoreState::Sharing{});store_pointer(arg(1),object);return done(0);
    }
    // 串流優先順序：每個設定檔最多一個；沒有時 GetStreamPrioritization 回 S_OK 與 NULL。
    if(name=="GetStreamPrioritization"){if(!arg(1))return done(e_invalidarg);store_pointer(arg(1),0);if(p.priority){part_hold(p.priority);store_pointer(arg(1),p.priority);}return done(0);}
    if(name=="SetStreamPrioritization"){
        if(!arg(1))return done(e_invalidarg);const auto f=s.priorities.find(arg(1));if(f==s.priorities.end())return done(e_invalidarg);
        for(const auto& r:f->second.records)if(find_stream(r.stream)==p.streams.end())return done(e_invalidarg);
        if(p.priority==arg(1))return done(0);
        ++f->second.references;const auto old=p.priority;p.priority=arg(1);if(old)part_release(old);return done(0);
    }
    if(name=="RemoveStreamPrioritization"){if(!p.priority)return done(asf_not_found);const auto old=p.priority;p.priority=0;part_release(old);return done(0);}
    if(name=="CreateNewStreamPrioritization"){
        // 建立尚未加入設定檔的優先順序物件；現有的串流優先順序要到 SetStreamPrioritization 指派新物件時才被取代（官方文件）。
        if(!arg(1))return done(e_invalidarg);store_pointer(arg(1),0);const auto object=create({"internal-wm-prioritization"},0);if(!object)return done(e_outofmemory);
        s.priorities.emplace(object,WmvcoreState::Priority{});store_pointer(arg(1),object);
        return done(0);
    }
    if(name=="GetExpectedPacketCount"){
        // (QWORD msDuration, QWORD* pcPackets)：依各串流位元率（位元率互斥群組取最高者）估計封包數。
        if(!arg(2))return done(e_invalidarg);store64(arg(2),wm::expected_packets(profile_settings(p),arg(1)));return done(0);
    }
    return done(e_notimpl);
}

if(family=="internal-wm-profile-manager" || family=="internal-wm-profile-manager-language"){
    const auto base=family=="internal-wm-profile-manager"?arg(0):arg(0)-unit;
    const auto found=s.managers.find(base);if(found==s.managers.end())return done(name=="AddRef" || name=="Release"?0U:e_unexpected);
    auto& g=found->second;
    if(name=="QueryInterface")return done(query({{{iid_unknown,iid_profile_manager,iid_profile_manager2},base},{{iid_profile_manager_language},base+unit}},g.references));
    if(name=="AddRef")return done(++g.references);
    if(name=="Release"){if(--g.references)return done(g.references);s.managers.erase(found);(void)free_heap(memory,base,state);return done(0);}
    const auto valid_version=[](std::uint32_t version){return version==0x00040000U || version==0x00070000U || version==0x00080000U || version==0x00090000U;};
    if(name=="GetUserLanguageID"){if(!arg(1))return done(e_pointer);store16(arg(1),g.language);return done(0);}
    if(name=="SetUserLanguageID"){if(u16(1)!=0x0409)return done(ns_nomatching_element);g.language=u16(1);return done(0);}
    if(name=="GetSystemProfileVersion"){if(!arg(1))return done(e_pointer);store32(arg(1),g.version);return done(0);}
    if(name=="SetSystemProfileVersion"){if(!valid_version(u32(1)))return done(e_invalidarg);g.version=u32(1);return done(0);}
    if(name=="GetSystemProfileCount"){if(!arg(1))return done(e_pointer);store32(arg(1),0);return done(0);}
    if(name=="LoadSystemProfile"){if(!arg(2))return done(e_pointer);store_pointer(arg(2),0);return done(e_invalidarg);} // 索引超出範圍（數量為 0）
    if(name=="LoadProfileByID"){if(!arg(2))return done(e_pointer);store_pointer(arg(2),0);if(!arg(1))return done(e_invalidarg);return done(ns_invalid_profile);}
    if(name=="CreateEmptyProfile"){
        // (WMT_VERSION dwVersion, IWMProfile**)
        if(!arg(2))return done(e_invalidarg);store_pointer(arg(2),0);if(!valid_version(u32(1)))return done(e_invalidarg);
        wm::ProfileSettings settings;settings.version=u32(1);return done(create_profile(settings,arg(2)));
    }
    if(name=="LoadProfileByData"){
        // (const WCHAR* pwszProfile, IWMProfile**)：設定檔 XML 最多 153600 個字元。
        if(!arg(2))return done(e_invalidarg);store_pointer(arg(2),0);if(!arg(1))return done(e_invalidarg);
        const auto text=read_text(arg(1),153601);if(text.size()>153600)return done(e_invalidarg);
        std::optional<wm::ProfileSettings> settings;
        try{settings=wm::load_profile_xml(text);}catch(const std::bad_alloc&){return done(e_outofmemory);}
        if(!settings)return done(ns_invalid_profile);
        return done(create_profile(std::move(*settings),arg(2)));
    }
    if(name=="SaveProfile"){
        // (IWMProfile*, WCHAR* pwszProfile, DWORD* pdwLength)：兩段式，長度為含結尾 0 的字元數；接受本引擎的設定檔與讀取器的 IWMProfile。
        if(!arg(1) || !arg(3))return done(e_invalidarg);
        const auto settings=object_settings(arg(1));if(!settings)return done(e_invalidarg);
        const auto text=wm::save_profile_xml(*settings);const std::uint64_t needed=text.size()+1;if(needed>UINT32_MAX)return done(e_outofmemory);
        if(!arg(2)){store32(arg(3),needed);return done(0);}
        if(load32(arg(3))<needed){store32(arg(3),needed);return done(asf_buffer_too_small);}
        write_text(arg(2),text);store32(arg(3),needed);return done(0);
    }
    return done(e_notimpl);
}
