// tdh.dll：ETW 事件的資訊清單解碼（TdhGetEventInformation、TdhGetProperty／TdhGetPropertySize、TdhGetEventMapInformation）與提供者
// 列舉（TdhEnumerateProviders、TdhEnumerateProviderFieldInformation、TdhQueryProviderFieldInformation）。由 windows_wevtapi_metadata.inc
// 引入，與 wevtapi 共用發行者查詢（WINEVT\Publishers\{GUID}）、資源檔 WEVT_TEMPLATE 的剖析（event_manifest.hpp）與訊息表；回傳值是 Win32
// 錯誤碼（invoke_wevtapi 把 EventError 轉成回傳值，不設定 LastError）。
// - 只有資訊清單提供者（DecodingSourceXMLFile）：WPP（EVENT_HEADER_FLAG_TRACE_MESSAGE）、傳統 MOF（CLASSIC_HEADER）與沒有登錄資訊清單的
//   事件回 ERROR_NOT_FOUND。本專案的 ETW 不附帶 TraceLogging 結構描述延伸資料，因此 TraceLogging 自我描述事件同樣找不到結構描述。
// - 屬性資料依範本欄位循序剖析：固定大小型別、以 NUL 結尾或指定長度（字元數）的字串、Binary、SID、Counted 型別（2 位元組長度前綴）、
//   指標（大小取自事件表頭的 32／64 位元旗標，其次為 TDH_CONTEXT_POINTERSIZE，再其次為呼叫程序）、個數與長度取自其他屬性
//   （PropertyParamCount／PropertyParamLength）以及一層結構。資料不足或格式不符回 ERROR_INVALID_DATA，未支援的輸入型別回 ERROR_NOT_SUPPORTED。
{
// EVENT_RECORD：EVENT_HEADER（80：Flags +4、ProviderId +24、EventDescriptor +40）、ETW_BUFFER_CONTEXT（4）、ExtendedDataCount（+84）、
// UserDataLength（+86）、ExtendedData*（+88）、UserData*（x86 +92／x64 +96）、UserContext*。
struct TdhRecord {WindowsGuid provider{};std::uint16_t flags{},id{},task{};std::uint8_t version{},channel{},level{},opcode{};std::uint64_t keywords{};
                  std::array<std::uint8_t,16> descriptor{};std::vector<std::uint8_t> data;};
const auto tdh_record=[&](std::uint64_t at){
    if(!at)throw EventError{87};TdhRecord record;std::array<std::uint8_t,80> header{};memory.read(GuestAddress{at},header);
    const auto u16_at=[&](std::size_t i){return static_cast<std::uint16_t>(header[i]|(header[i+1]<<8));};
    record.flags=u16_at(4);std::copy_n(header.begin()+24,16,record.provider.begin());std::copy_n(header.begin()+40,16,record.descriptor.begin());
    record.id=u16_at(40);record.version=header[42];record.channel=header[43];record.level=header[44];record.opcode=header[45];record.task=u16_at(46);
    for(unsigned i=0;i<8;++i)record.keywords|=std::uint64_t{header[48+i]}<<(8*i);
    const auto length=static_cast<std::size_t>(memory.load(GuestAddress{at+86},16));const auto data=memory.load(GuestAddress{at+(x86_?92U:96U)},bits);
    if(length && !data)throw EventError{87};record.data.resize(length);if(length)memory.read(GuestAddress{data},record.data);
    return record;};
// TDH_CONTEXT {ParameterValue（8）, ParameterType, ParameterSize}：型別不可重複、須小於 TDH_CONTEXT_MAXIMUM；TDH_CONTEXT_POINTERSIZE 為 4 或 8。
const auto tdh_pointer=[&](const TdhRecord& record,std::uint32_t count,std::uint64_t contexts){
    if(count && !contexts)throw EventError{87};
    unsigned size=0;std::uint32_t seen=0;
    for(std::uint32_t i=0;i<count;++i){
        const auto at=contexts+std::uint64_t{i}*16;const auto type=static_cast<std::uint32_t>(memory.load(GuestAddress{at+8},32));
        if(type>=5 || (seen&(1U<<type)))throw EventError{87};seen|=1U<<type;
        if(type==3){const auto value=memory.load(GuestAddress{at},64);if(value!=4 && value!=8)throw EventError{87};size=static_cast<unsigned>(value);}
    }
    if(record.flags&0x20U)return 4U;if(record.flags&0x40U)return 8U;return size?size:unit;};
// 依 GUID 開啟資訊清單提供者；同時取回 WEVT_TEMPLATE 的完整剖析（欄位、對應表）。找不到發行者或結構描述為 ERROR_NOT_FOUND，
// 資源檔不存在為 ERROR_FILE_NOT_FOUND。
// 錯誤：發行者不存在為 ERROR_NOT_FOUND，資源檔或模組找不到為 ERROR_FILE_NOT_FOUND，沒有 WEVT_TEMPLATE 為 ERROR_RESOURCE_TYPE_NOT_FOUND，其餘照原值。
const auto tdh_open=[&](const WindowsGuid& guid,event_manifest::Provider& manifest)->EventPublisherMetadata{
    // 語言 0（與 EvtOpenPublisherMetadata 的 Locale 0 相同）：訊息依執行緒與程序的介面語言、英文順序查找，都沒有時用模組內任一語言。
    try{auto publisher=md_open(lower(windows_guid_text(guid)),0,&manifest);if(publisher.legacy)throw EventError{1168};return publisher;}
    catch(const EventError& error){throw EventError{error.code==15002?1168U:error.code==3 || error.code==126?2U:error.code};}};
const auto tdh_schema=[&](const TdhRecord& record,EventPublisherMetadata& publisher,event_manifest::Provider& manifest)->const event_manifest::Event&{
    if(record.flags&0x108U)throw EventError{1168}; // WPP 與傳統 MOF 事件沒有資訊清單
    publisher=tdh_open(record.provider,manifest);
    for(const auto& event:manifest.events)if(event.id==record.id && event.version==record.version)return event;
    throw EventError{1168};};
// 輸出：*pBufferSize 輸入為緩衝區大小、輸出為所需大小；不足或沒有緩衝區時 ERROR_INSUFFICIENT_BUFFER。
const auto tdh_emit=[&](const std::vector<std::uint8_t>& output,std::uint64_t buffer,std::uint64_t size_at){
    if(!size_at)throw EventError{87};const auto capacity=static_cast<std::uint32_t>(memory.load(GuestAddress{size_at},32));
    memory.store(GuestAddress{size_at},32,output.size());
    if(capacity<output.size() || !buffer)throw EventError{122};memory.write(GuestAddress{buffer},output);};
const auto tdh_put=[](std::vector<std::uint8_t>& out,std::size_t at,std::uint64_t value,unsigned size){for(unsigned i=0;i<size;++i)out[at+i]=static_cast<std::uint8_t>(value>>(8*i));};
// 字串接在輸出尾端（UTF-16、NUL 結尾），回傳相對於結構開頭的位移。
const auto tdh_text=[](std::vector<std::uint8_t>& out,const std::u16string& text)->std::uint32_t{
    const auto at=static_cast<std::uint32_t>(out.size());for(const auto c:text){out.push_back(static_cast<std::uint8_t>(c));out.push_back(static_cast<std::uint8_t>(c>>8));}
    out.push_back(0);out.push_back(0);return at;};
const auto tdh_message=[&](const EventPublisherMetadata& publisher,std::uint32_t id)->std::optional<std::u16string>{
    if(id==0xffffffffU)return std::nullopt;auto text=md_message(publisher,0,id);if(!text)return std::nullopt;
    while(!text->empty() && (text->back()==u'\r' || text->back()==u'\n'))text->pop_back();return text;};
// 作業碼名稱：發行者陣列的值為（作業碼 << 16）｜所屬工作，先找事件的工作、再找不屬於工作的作業碼，最後是 winmeta 的標準作業碼。
const auto tdh_opcode=[&](const EventPublisherMetadata& publisher,std::uint16_t task,std::uint8_t opcode)->std::optional<std::u16string>{
    for(const std::uint64_t value:{(std::uint64_t{opcode}<<16)|task,std::uint64_t{opcode}<<16})
        for(const auto& item:publisher.arrays[3])if(item.value==value){
            if(auto text=tdh_message(publisher,item.message))return text;
            if(!item.name.empty())return item.name;
        }
    return md_item_text(nullptr,3,opcode);};
// 屬性資料的位置：每個欄位最近一次解碼的範圍與各元素範圍；結構另記每個元素的成員範圍。
struct TdhSlice {std::size_t offset{},size{};std::vector<std::pair<std::size_t,std::size_t>> items;};
struct TdhLayout {std::vector<TdhSlice> values;std::map<std::pair<std::size_t,std::size_t>,std::vector<TdhSlice>> members;};
const auto tdh_layout=[&](const event_manifest::Event& event,const std::vector<std::uint8_t>& data,unsigned pointer){
    const auto& fields=event.fields;TdhLayout layout;layout.values.resize(fields.size());
    std::vector<std::optional<std::uint64_t>> numbers(fields.size());std::size_t cursor=0;
    const auto reference=[&](std::uint16_t index){if(index>=fields.size() || !numbers[index])throw EventError{13};return *numbers[index];};
    // length：有長度（參照其他欄位或非 0 的固定值）時為字元數／位元組數，參照值為 0 也是指定長度；沒有長度時字串以 NUL 結尾。
    const auto element_size=[&](const event_manifest::Field& field,std::size_t at,std::optional<std::uint64_t> length)->std::size_t{
        const auto remain=data.size()-at;
        const auto fixed=[&](std::uint64_t size)->std::size_t{if(size>remain)throw EventError{13};return static_cast<std::size_t>(size);};
        switch(field.in_type){
            case 1:{if(length)return fixed(2**length);for(std::size_t i=at;i+1<data.size();i+=2)if(!data[i] && !data[i+1])return i+2-at;return remain&~std::size_t{1};}
            case 2:{if(length)return fixed(*length);for(std::size_t i=at;i<data.size();++i)if(!data[i])return i+1-at;return remain;}
            case 3:case 4:return fixed(1);
            case 5:case 6:return fixed(2);
            case 7:case 8:case 11:case 13:case 20:return fixed(4);
            case 9:case 10:case 12:case 17:case 21:return fixed(8);
            case 15:case 18:return fixed(16);
            case 14:return fixed(length.value_or(0));
            case 16:return fixed(pointer);
            case 19:{(void)fixed(8);return fixed(8+4*std::uint64_t{data[at+1]});}
            case 22:case 23:case 25:{(void)fixed(2);return fixed(2+std::uint64_t{static_cast<unsigned>(data[at]|(data[at+1]<<8))});}
            default:throw EventError{50};
        }};
    // 整數型別的純量值（供其他屬性當個數或長度）。
    const auto integer_at=[&](const event_manifest::Field& field,std::size_t at)->std::optional<std::uint64_t>{
        unsigned size=0;
        switch(field.in_type){case 3:case 4:size=1;break;case 5:case 6:size=2;break;case 7:case 8:case 13:case 20:size=4;break;case 9:case 10:case 21:size=8;break;default:return std::nullopt;}
        std::uint64_t value=0;for(unsigned i=0;i<size;++i)value|=std::uint64_t{data[at+i]}<<(8*i);return value;};
    // 個數：參照其他欄位、固定個數（可為 0），否則為單一值；長度：參照其他欄位或固定值（0 表示依型別決定）。
    const auto count_of=[&](const event_manifest::Field& field){
        const std::uint64_t count=(field.flags&event_manifest::field_count_reference)?reference(field.count)
                                  :(field.flags&event_manifest::field_fixed_count)?field.count:std::max<std::uint64_t>(field.count,1);
        if(count>data.size()+0x10000U)throw EventError{13};return count;};
    const auto scalar=[&](std::size_t index)->TdhSlice{
        const auto& field=fields[index];const auto count=count_of(field);
        const auto length=(field.flags&event_manifest::field_length_reference)?std::optional<std::uint64_t>{reference(field.length)}
                          :field.length?std::optional<std::uint64_t>{field.length}:std::nullopt;
        TdhSlice slice;slice.offset=cursor;
        for(std::uint64_t e=0;e<count;++e){const auto size=element_size(field,cursor,length);slice.items.emplace_back(cursor,size);cursor+=size;}
        slice.size=cursor-slice.offset;numbers[index]=count==1?integer_at(field,slice.offset):std::nullopt;
        return slice;};
    for(std::size_t index=0;index<std::min<std::size_t>(event.top_fields,fields.size());++index){
        const auto& field=fields[index];
        if(!(field.flags&event_manifest::field_struct)){layout.values[index]=scalar(index);continue;}
        const auto count=count_of(field);TdhSlice slice;slice.offset=cursor;
        for(std::uint64_t e=0;e<count;++e){
            const auto start=cursor;std::vector<TdhSlice> members;
            for(std::size_t m=0;m<field.struct_members;++m){const auto member_index=std::size_t{field.struct_start}+m;members.push_back(scalar(member_index));layout.values[member_index]=members.back();}
            layout.members[{index,static_cast<std::size_t>(e)}]=std::move(members);slice.items.emplace_back(start,cursor-start);
        }
        slice.size=cursor-slice.offset;layout.values[index]=std::move(slice);
    }
    return layout;};
// PROPERTY_DATA_DESCRIPTOR {PropertyName（ULONGLONG 指標）, ArrayIndex, Reserved}：一個描述元選頂層屬性，兩個描述元選結構元素的成員；
// ArrayIndex 為 ULONG_MAX 時取整個陣列。回傳（位移, 大小）。
const auto tdh_select=[&](const event_manifest::Event& event,const TdhLayout& layout,std::uint32_t count,std::uint64_t descriptors)->std::pair<std::size_t,std::size_t>{
    if(!count || count>2 || !descriptors)throw EventError{87};
    const auto entry=[&](std::uint32_t i){
        const auto at=descriptors+std::uint64_t{i}*16;auto name=memory.load(GuestAddress{at},64);if(x86_)name&=UINT32_MAX;if(!name)throw EventError{87};
        return std::pair{read_utf16(memory,GuestAddress{name},4096),static_cast<std::uint32_t>(memory.load(GuestAddress{at+8},32))};};
    const auto pick=[&](const TdhSlice& slice,std::uint32_t index)->std::pair<std::size_t,std::size_t>{
        if(index==UINT32_MAX)return {slice.offset,slice.size};if(index>=slice.items.size())throw EventError{87};return slice.items[index];};
    const auto& fields=event.fields;const auto [first,first_index]=entry(0);
    const auto top_level=std::min<std::size_t>(event.top_fields,fields.size());
    std::size_t top=top_level;for(std::size_t i=0;i<top_level;++i)if(fields[i].name==first){top=i;break;}
    if(top==top_level)throw EventError{1168};
    if(count==1)return pick(layout.values[top],first_index);
    const auto& parent=fields[top];if(!(parent.flags&event_manifest::field_struct))throw EventError{87};
    const auto elements=layout.values[top].items.size();
    const std::size_t element=first_index==UINT32_MAX && elements==1?0:first_index;if(element>=elements)throw EventError{87};
    const auto [second,second_index]=entry(1);
    for(std::size_t m=0;m<parent.struct_members;++m)if(fields[std::size_t{parent.struct_start}+m].name==second)return pick(layout.members.at({top,element})[m],second_index);
    throw EventError{1168};};
// 提供者欄位（EVENT_FIELD_TYPE：0 關鍵字、1 層級、2 通道、3 工作、4 作業碼）→ 發行者中繼資料的物件陣列。
const auto tdh_fields=[&](std::uint64_t guid_at,std::uint32_t type,std::optional<std::uint64_t> value,std::uint64_t buffer,std::uint64_t size_at){
    if(!guid_at || !size_at)throw EventError{87};if(type>4)throw EventError{50};
    WindowsGuid guid{};memory.read(GuestAddress{guid_at},guid);event_manifest::Provider manifest;const auto publisher=tdh_open(guid,manifest);
    constexpr unsigned kinds[]{4,1,0,2,3};const auto& items=publisher.arrays[kinds[type]];
    std::vector<const EventMetadataItem*> chosen;
    for(const auto& item:items){
        if(value && (type==0?!(item.value && (item.value&*value)==item.value):item.value!=*value))continue;
        chosen.push_back(&item);
    }
    if(chosen.empty())throw EventError{1168};
    std::vector<std::uint8_t> out(8+chosen.size()*16);tdh_put(out,0,chosen.size(),4);tdh_put(out,4,type,4);
    for(std::size_t i=0;i<chosen.size();++i){
        const auto at=8+i*16;tdh_put(out,at+8,chosen[i]->value,8);
        if(!chosen[i]->name.empty())tdh_put(out,at,tdh_text(out,chosen[i]->name),4);
        if(const auto description=tdh_message(publisher,chosen[i]->message))tdh_put(out,at+4,tdh_text(out,*description),4);
    }
    tdh_emit(out,buffer,size_at);};
if(symbol=="TdhEnumerateProviders"){
    // (pBuffer, pBufferSize)：PROVIDER_ENUMERATION_INFO {NumberOfProviders, Padding, TRACE_PROVIDER_INFO[] {GUID, SchemaSource, ProviderNameOffset}}。
    if(!arg(1))throw EventError{87};
    std::vector<std::pair<WindowsGuid,std::u16string>> providers;
    {RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);if(transaction.error)throw EventError{transaction.error};
        for(const auto& [key,values]:runtime_.registry.keys){(void)values;
            if(!key.starts_with(md_publishers_prefix))continue;const auto rest=key.substr(md_publishers_prefix.size());if(rest.empty() || rest.find(u'\\')!=rest.npos)continue;
            const auto guid=parse_windows_guid(rest,true);if(!guid)continue;
            auto name=string_value_of(md_value(key,u""),u"");providers.emplace_back(*guid,name.empty()?md_last(key,rest):std::move(name));}}
    std::vector<std::uint8_t> out(8+providers.size()*24);tdh_put(out,0,providers.size(),4);
    for(std::size_t i=0;i<providers.size();++i){const auto at=8+i*24;std::copy(providers[i].first.begin(),providers[i].first.end(),out.begin()+static_cast<std::ptrdiff_t>(at));
        tdh_put(out,at+20,tdh_text(out,providers[i].second),4);}
    tdh_emit(out,arg(0),arg(1));
}else if(symbol=="TdhEnumerateProviderFieldInformation")tdh_fields(arg(0),md_u32(1),std::nullopt,arg(2),arg(3));
else if(symbol=="TdhQueryProviderFieldInformation"){
    // (pGuid, ULONGLONG EventFieldValue（描述元標為 64 位元引數）, EventFieldType, pBuffer, pBufferSize)：關鍵字依位元遮罩，其餘欄位依值相等。
    tdh_fields(arg(0),md_u32(2),arg(1),arg(3),arg(4));
}else if(symbol=="TdhGetEventInformation"){
    // (pEvent, TdhContextCount, pTdhContext, pBuffer, pBufferSize)：TRACE_EVENT_INFO（固定 112 位元組）＋EVENT_PROPERTY_INFO[]（各 24）＋字串。
    const auto record=tdh_record(arg(0));const auto pointer=tdh_pointer(record,md_u32(1),arg(2));if(!arg(4))throw EventError{87};
    EventPublisherMetadata publisher;event_manifest::Provider manifest;const auto& event=tdh_schema(record,publisher,manifest);
    const auto& fields=event.fields;
    std::vector<std::uint8_t> out(112+fields.size()*24);
    std::copy(record.provider.begin(),record.provider.end(),out.begin());std::copy(record.descriptor.begin(),record.descriptor.end(),out.begin()+32);
    const auto optional_text=[&](std::size_t at,const std::optional<std::u16string>& text){if(text && !text->empty())tdh_put(out,at,tdh_text(out,*text),4);};
    tdh_put(out,52,tdh_text(out,publisher.name),4);
    optional_text(56,md_item_text(&publisher,1,record.level));
    if(record.channel)for(const auto& item:publisher.arrays[0])if(item.value==record.channel){auto text=tdh_message(publisher,item.message);optional_text(60,text?text:std::optional<std::u16string>{item.name});break;}
    {   // 關鍵字名稱清單：每個名稱 NUL 結尾，最後再一個 NUL。
        std::vector<std::u16string> names;
        for(unsigned bit=0;bit<64;++bit)if(record.keywords&(std::uint64_t{1}<<bit))if(auto text=md_item_text(&publisher,4,std::uint64_t{1}<<bit))if(!text->empty())names.push_back(std::move(*text));
        if(!names.empty()){tdh_put(out,64,out.size(),4);for(const auto& name:names)(void)tdh_text(out,name);out.push_back(0);out.push_back(0);}
    }
    if(record.task)optional_text(68,md_item_text(&publisher,2,record.task));
    optional_text(72,tdh_opcode(publisher,record.task,record.opcode));
    if(event.message!=0xffffffffU)optional_text(76,md_message(publisher,0,event.message));
    optional_text(80,tdh_message(publisher,publisher.message));
    tdh_put(out,100,fields.size(),4);tdh_put(out,104,std::min<std::size_t>(event.top_fields,fields.size()),4);
    tdh_put(out,108,event.has_template && !fields.empty()?1U:0U,4);
    for(std::size_t i=0;i<fields.size();++i){
        // EVENT_PROPERTY_INFO：Flags、NameOffset、{InType, OutType, MapNameOffset}｜{StructStartIndex, NumOfStructMembers}、count｜countPropertyIndex、
        // length｜lengthPropertyIndex、Reserved。單一值的個數為 1。資訊清單對固定大小型別不存長度，length 填型別大小
        // （字串、Binary、SID、計數字串與結構沒有指定長度時為 0）。
        const auto at=112+i*24;const auto& field=fields[i];tdh_put(out,at,event_manifest::property_flags(field),4);tdh_put(out,at+4,tdh_text(out,field.name),4);
        if(field.flags&event_manifest::field_struct){tdh_put(out,at+8,field.struct_start,2);tdh_put(out,at+10,field.struct_members,2);}
        else{tdh_put(out,at+8,field.in_type,2);tdh_put(out,at+10,field.out_type,2);if(!field.map.empty())tdh_put(out,at+12,tdh_text(out,field.map),4);}
        const bool listed=(field.flags&(event_manifest::field_count_reference|event_manifest::field_fixed_count))!=0;
        std::uint64_t length=field.length;
        if(!length && !(field.flags&(event_manifest::field_struct|event_manifest::field_length_reference)))switch(field.in_type){
            case 3:case 4:length=1;break;case 5:case 6:length=2;break;case 7:case 8:case 11:case 13:case 20:length=4;break;
            case 9:case 10:case 12:case 17:case 21:length=8;break;case 15:case 18:length=16;break;case 16:length=pointer;break;default:break;}
        tdh_put(out,at+16,listed?field.count:std::max<std::uint16_t>(field.count,1),2);tdh_put(out,at+18,length,2);
    }
    tdh_emit(out,arg(3),arg(4));
}else if(symbol=="TdhGetEventMapInformation"){
    // (pEvent, pMapName, pBuffer, pBufferSize)：EVENT_MAP_INFO {NameOffset, Flag, EntryCount, MapEntryValueType} 16 位元組＋EVENT_MAP_ENTRY[] {OutputOffset, Value}。
    const auto record=tdh_record(arg(0));if(!arg(1) || !arg(3))throw EventError{87};const auto name=string(arg(1));
    if(record.flags&0x108U)throw EventError{1168};
    event_manifest::Provider manifest;const auto publisher=tdh_open(record.provider,manifest);
    const auto map=std::find_if(manifest.maps.begin(),manifest.maps.end(),[&](const event_manifest::Map& item){return item.name==name;});
    if(map==manifest.maps.end())throw EventError{1168};
    std::vector<std::uint8_t> out(16+map->entries.size()*8);tdh_put(out,4,map->bitmap?2U:1U,4);tdh_put(out,8,map->entries.size(),4);
    for(std::size_t i=0;i<map->entries.size();++i){const auto at=16+i*8;tdh_put(out,at+4,map->entries[i].first,4);
        // 與 Windows 相同：訊息結尾的換行換成一個空白（TdhGetEventMapInformation 文件說明對應表字串尾端帶一個空白）。
        auto text=md_message(publisher,0,map->entries[i].second).value_or(std::u16string{});bool trimmed=false;
        while(!text.empty() && (text.back()==u'\r' || text.back()==u'\n')){text.pop_back();trimmed=true;}if(trimmed)text.push_back(u' ');
        tdh_put(out,at,tdh_text(out,text),4);}
    tdh_put(out,0,tdh_text(out,map->name),4);
    tdh_emit(out,arg(2),arg(3));
}else if(symbol=="TdhGetPropertySize" || symbol=="TdhGetProperty"){
    // TdhGetPropertySize(pEvent, TdhContextCount, pTdhContext, PropertyDataCount, pPropertyData, pPropertySize)；
    // TdhGetProperty(pEvent, TdhContextCount, pTdhContext, PropertyDataCount, pPropertyData, BufferSize, pBuffer)。
    const auto record=tdh_record(arg(0));const auto pointer=tdh_pointer(record,md_u32(1),arg(2));
    EventPublisherMetadata publisher;event_manifest::Provider manifest;const auto& event=tdh_schema(record,publisher,manifest);
    const auto layout=tdh_layout(event,record.data,pointer);const auto [offset,size]=tdh_select(event,layout,md_u32(3),arg(4));
    if(symbol=="TdhGetPropertySize"){if(!arg(5))throw EventError{87};memory.store(GuestAddress{arg(5)},32,size);}
    else{
        if(md_u32(5)<size)throw EventError{122};if(size && !arg(6))throw EventError{87};
        if(size)memory.write(GuestAddress{arg(6)},std::span(record.data).subspan(offset,size));
    }
}else throw HostCallFault("未知的 tdh 服務："+std::string(symbol));
result=0;
}
