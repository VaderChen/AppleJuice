// wevtapi 發行者／事件中繼資料、查詢與事件資訊、訊息排版與記錄封存。由 windows_wevtapi.inc 的 invoke_wevtapi 在 try 區塊內引入，
// 沿用其 session、string、new_handle、file_records、write_variant、dword_value、string_value_of。
// - 發行者：資訊清單發行者（HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\WINEVT\Publishers\{GUID}：預設值為名稱，ResourceFileName／
//   MessageFileName／ParameterFileName，ChannelReferences\<n> 的預設值、Id、Flags；層級、工作、作業碼、關鍵字與事件定義來自資源檔的
//   WEVT_TEMPLATE，由 event_manifest.hpp 剖析），以及傳統事件來源（EventLog\<記錄>\<來源>：EventMessageFile、ParameterMessageFile、
//   CategoryMessageFile、ProviderGuid）。名稱相同時資訊清單發行者優先。
// - 訊息檔以 LoadLibraryExW（資料檔＋映像資源）載入，經 FindResourceExW／LoadResource 讀 RT_MESSAGETABLE，與 FormatMessage 共用訊息表解析；
//   同一次呼叫載入的模組在離開時釋放。檔案路徑先經 ExpandEnvironmentStringsW 展開。
// - 本專案的記錄紀錄都是 EVENTLOGRECORD（傳統事件）：事件訊息以完整事件識別碼查詢，工作為類別，層級由事件類型推得，關鍵字為 Classic
//   或稽核成功／失敗；winmeta 的標準層級、工作、作業碼與關鍵字名稱在發行者沒有定義時使用。
// - tdh.dll 的 Tdh* 也由此進入（windows_tdh.inc），共用發行者查詢與 WEVT_TEMPLATE 剖析。
{
GuestScratch md_scratch(*this,memory,state);
std::map<std::u16string,std::uint64_t> md_modules;
const auto md_free=[&]{for(const auto& [path,module]:md_modules){(void)path;if(module)(void)nested_service(state,memory,"kernel32.dll","FreeLibrary",{module});}md_modules.clear();};
struct MdRelease {decltype(md_free)& release;~MdRelease(){try{release();}catch(...){}}} md_release{md_free};
const auto md_u32=[&](unsigned index){return static_cast<std::uint32_t>(arg(index));};
const auto md_publishers_prefix=std::u16string(1,u'\2')+u"\\software\\microsoft\\windows\\currentversion\\winevt\\publishers\\";
const auto md_legacy_prefix=std::u16string(1,u'\2')+std::u16string(eventlog_prefix);
const auto md_last=[&](const std::u16string& key,const std::u16string& fallback){
    const auto display=runtime_.registry.display_names.find(key);
    return display!=runtime_.registry.display_names.end() && !display->second.empty()?display->second.substr(display->second.find_last_of(u'\\')+1):fallback;};
const auto md_value=[&](const std::u16string& key,std::u16string_view name)->const RegistryValue*{
    const auto found=runtime_.registry.keys.find(key);if(found==runtime_.registry.keys.end())return nullptr;
    const auto value=found->second.find(std::u16string(name));return value==found->second.end()?nullptr:&value->second;};
const auto md_utf16=[](const EventValue& value){std::u16string out;for(std::size_t i=0;i+1<value.bytes.size();i+=2){const auto c=static_cast<char16_t>(value.bytes[i]|(value.bytes[i+1]<<8));if(!c)break;out.push_back(c);}return out;};
// 發行者名稱的比對鍵：與登錄機碼相同的逐字元 Unicode 小寫折疊（傳統事件來源的機碼名稱已折疊），兩種來源的名稱因此能互相比對與去重。
const auto md_fold=[](std::u16string_view text){std::u16string out;out.reserve(text.size());for(const auto c:text)out.push_back(unicode_case_unit(c,false));return out;};
// 已安裝的發行者名稱（折疊後的鍵→顯示名稱）。
const auto md_names=[&]{
    RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);if(transaction.error)throw EventError{transaction.error};
    std::map<std::u16string,std::u16string> names;
    for(const auto& [key,values]:runtime_.registry.keys){(void)values;
        if(key.starts_with(md_publishers_prefix)){
            const auto rest=key.substr(md_publishers_prefix.size());if(rest.empty() || rest.find(u'\\')!=rest.npos)continue;
            const auto name=string_value_of(md_value(key,u""),u"");if(!name.empty())names.emplace(md_fold(name),name);
        }else if(key.starts_with(md_legacy_prefix)){
            const auto rest=key.substr(md_legacy_prefix.size());const auto slash=rest.find(u'\\');
            if(slash==rest.npos || !slash || slash+1==rest.size() || rest.find(u'\\',slash+1)!=rest.npos)continue;
            names.emplace(md_fold(rest.substr(slash+1)),md_last(key,rest.substr(slash+1)));
        }
    }
    return names;};
// 登錄中的發行者資料（交易內只複製字串，載入檔案在交易外進行）。
struct MdRaw {bool legacy{};std::u16string name,resource,message,parameter,category,guid;std::vector<EventMetadataItem> channels;};
const auto md_find=[&](const std::u16string& requested)->std::optional<MdRaw>{
    const auto wanted=md_fold(requested);
    RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);if(transaction.error)throw EventError{transaction.error};
    for(const auto& [key,values]:runtime_.registry.keys){(void)values;
        if(!key.starts_with(md_publishers_prefix))continue;const auto rest=key.substr(md_publishers_prefix.size());if(rest.empty() || rest.find(u'\\')!=rest.npos)continue;
        const auto name=string_value_of(md_value(key,u""),u"");if(md_fold(name)!=wanted && md_fold(rest)!=wanted)continue;
        MdRaw raw;raw.name=name.empty()?md_last(key,rest):name;raw.guid=md_last(key,rest);
        raw.resource=string_value_of(md_value(key,u"resourcefilename"),u"");raw.message=string_value_of(md_value(key,u"messagefilename"),u"");
        raw.parameter=string_value_of(md_value(key,u"parameterfilename"),u"");
        const auto references=key+u"\\channelreferences\\";std::map<std::uint32_t,EventMetadataItem> ordered;
        for(const auto& [child,child_values]:runtime_.registry.keys){(void)child_values;
            if(!child.starts_with(references))continue;const auto number=child.substr(references.size());
            if(number.empty() || number.size()>9 || number.find_first_not_of(u"0123456789")!=number.npos)continue;
            std::uint32_t index=0;for(const auto c:number)index=index*10+static_cast<std::uint32_t>(c-u'0');
            EventMetadataItem item;item.name=string_value_of(md_value(child,u""),u"");item.value=dword_value(md_value(child,u"id"),0);
            item.flags=dword_value(md_value(child,u"flags"),0);item.index=index;ordered.emplace(index,std::move(item));
        }
        for(auto& [index,item]:ordered){(void)index;raw.channels.push_back(std::move(item));}
        return raw;
    }
    for(const auto& [key,values]:runtime_.registry.keys){(void)values;
        if(!key.starts_with(md_legacy_prefix))continue;const auto rest=key.substr(md_legacy_prefix.size());const auto slash=rest.find(u'\\');
        if(slash==rest.npos || !slash || slash+1==rest.size() || rest.find(u'\\',slash+1)!=rest.npos || md_fold(rest.substr(slash+1))!=wanted)continue;
        MdRaw raw;raw.legacy=true;raw.name=md_last(key,rest.substr(slash+1));
        raw.message=string_value_of(md_value(key,u"eventmessagefile"),u"");raw.resource=raw.message;
        raw.parameter=string_value_of(md_value(key,u"parametermessagefile"),u"");raw.category=string_value_of(md_value(key,u"categorymessagefile"),u"");
        raw.guid=string_value_of(md_value(key,u"providerguid"),u"");
        const auto log=rest.substr(0,slash);EventMetadataItem item;item.name=builtin_channel(log);if(item.name.empty())item.name=md_last(md_legacy_prefix+log,log);
        raw.channels.push_back(std::move(item));return raw;
    }
    return std::nullopt;};
const auto md_expand=[&](const std::u16string& text)->std::u16string{
    if(text.find(u'%')==text.npos)return text;
    const auto source=md_scratch.text(text),target=md_scratch.allocate(65536);if(!source || !target)throw EventError{8};
    const auto chars=static_cast<std::uint32_t>(nested_service(state,memory,"kernel32.dll","ExpandEnvironmentStringsW",{source,target,32768}));
    if(!chars || chars>32768)throw EventError{87};return read_utf16(memory,GuestAddress{target},32768);};
const auto md_module=[&](const std::u16string& path)->std::uint64_t{
    const auto key=lower(path);if(const auto found=md_modules.find(key);found!=md_modules.end())return found->second;
    const auto text=md_scratch.text(path);if(!text)throw EventError{8};
    auto module=nested_service(state,memory,"kernel32.dll","LoadLibraryExW",{text,0,0x22});if(x86_)module&=UINT32_MAX;
    md_modules.emplace(key,module);return module;};
// (資源位址, 大小)；找不到時位址為 0。FindResourceExW 的語言 0 依使用者介面語言選擇，指定語言找不到時退回主要語言與中性語言。
const auto md_resource=[&](std::uint64_t module,std::uint64_t type,std::uint16_t language)->std::pair<std::uint64_t,std::uint32_t>{
    auto info=nested_service(state,memory,"kernel32.dll","FindResourceExW",{module,type,1,language});if(x86_)info&=UINT32_MAX;if(!info)return {};
    auto address=nested_service(state,memory,"kernel32.dll","LoadResource",{module,info});if(x86_)address&=UINT32_MAX;
    const auto length=static_cast<std::uint32_t>(nested_service(state,memory,"kernel32.dll","SizeofResource",{module,info}));
    if(!address || !length)return {};return {address,length};};
// MESSAGE_RESOURCE_ENTRY 的文字（Flags 1 為 UTF-16，否則為 ANSI）。
const auto md_entry_text=[&](std::uint64_t entry){
    const auto length=memory.load(GuestAddress{entry},16);const bool wide=(memory.load(GuestAddress{entry+2},16)&1U)!=0;
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(length-4));if(!bytes.empty())memory.read(GuestAddress{entry+4},bytes);
    std::u16string text;
    if(wide){for(std::size_t i=0;i+1<bytes.size();i+=2){const auto c=static_cast<char16_t>(bytes[i]|(bytes[i+1]<<8));if(!c)break;text.push_back(c);}}
    else{std::string ansi;for(const auto b:bytes){if(!b)break;ansi.push_back(static_cast<char>(b));}text=ansi_to_utf16_lossy(ansi);}
    return text;};
// which：0 事件／發行者訊息（MessageFile）、1 參數訊息（ParameterFile）、2 類別訊息（CategoryMessageFile）；可列多個檔案（分號分隔），依序查找。
const auto md_message=[&](const EventPublisherMetadata& publisher,unsigned which,std::uint32_t id)->std::optional<std::u16string>{
    if(publisher.archived){const auto& table=publisher.archive[which];const auto found=table.find(id);if(found==table.end())return std::nullopt;return found->second;}
    const auto& files=which==0?publisher.message_file:which==1?publisher.parameter_file:publisher.category_file;
    for(std::size_t start=0;start<files.size();){
        auto end=files.find(u';',start);if(end==files.npos)end=files.size();
        auto path=files.substr(start,end-start);start=end+1;
        while(!path.empty() && path.front()==u' ')path.erase(0,1);while(!path.empty() && path.back()==u' ')path.pop_back();if(path.empty())continue;
        const auto module=md_module(path);if(!module)continue;
        const auto [table,length]=md_resource(module,11,static_cast<std::uint16_t>(publisher.locale));if(!table)continue;
        if(const auto entry=message_table_entry(memory,table,length,id))return md_entry_text(entry);
    }
    return std::nullopt;};
// manifest 不為空時另外取回 WEVT_TEMPLATE 中該提供者的完整剖析（tdh 需要欄位與對應表）。
const auto md_open=[&](const std::u16string& requested,std::uint32_t locale,event_manifest::Provider* manifest=nullptr)->EventPublisherMetadata{
    auto raw=md_find(requested);if(!raw)throw EventError{15002};
    EventPublisherMetadata md;md.name=raw->name;md.legacy=raw->legacy;md.locale=locale;
    if(const auto parsed=parse_windows_guid(raw->guid,true))md.guid=*parsed;
    md.resource_file=md_expand(raw->resource);md.message_file=md_expand(raw->message);md.parameter_file=md_expand(raw->parameter);md.category_file=md_expand(raw->category);
    md.arrays[0]=std::move(raw->channels);
    if(!md.legacy){
        if(md.resource_file.empty())throw EventError{2};
        const auto module=md_module(md.resource_file);if(!module)throw EventError{last_error_?last_error_:2U};
        const auto type=md_scratch.text(u"WEVT_TEMPLATE");if(!type)throw EventError{8};
        const auto [address,length]=md_resource(module,type,0);if(!address)throw EventError{1813};
        std::vector<std::uint8_t> bytes(length);memory.read(GuestAddress{address},bytes);
        std::vector<event_manifest::Provider> providers;
        try{providers=event_manifest::parse(bytes);}catch(const std::invalid_argument&){throw EventError{13};}
        const auto provider=std::find_if(providers.begin(),providers.end(),[&](const event_manifest::Provider& item){return item.guid==md.guid;});
        if(provider==providers.end())throw EventError{15002};
        md.message=provider->message;if(manifest)*manifest=*provider;
        const auto items=[](const std::vector<event_manifest::Item>& source){
            std::vector<EventMetadataItem> out;for(const auto& item:source)out.push_back({item.name,item.value,item.message,item.flags,0,item.guid});return out;};
        md.arrays[1]=items(provider->levels);md.arrays[2]=items(provider->tasks);md.arrays[3]=items(provider->opcodes);md.arrays[4]=items(provider->keywords);
        if(md.arrays[0].empty()){md.arrays[0]=items(provider->channels);for(std::size_t i=0;i<md.arrays[0].size();++i)md.arrays[0][i].index=static_cast<std::uint32_t>(i);}
        else for(auto& reference:md.arrays[0])for(const auto& defined:provider->channels)if(defined.value==reference.value){reference.message=defined.message;if(reference.name.empty())reference.name=defined.name;}
        for(const auto& event:provider->events)
            md.events.push_back({event.id,event.version,event.channel,event.level,event.opcode,event.task,event.message,event.keywords,event_manifest::template_xml(event)});
    }
    return md;};
// LocaleMetaData：<記錄檔所在資料夾>\LocaleMetaData\<檔名（不含副檔名）>_<LCID>.MTA。
const auto md_archive_path=[&](const std::u16string& log,std::uint32_t lcid){
    const auto slash=log.find_last_of(u"\\/");const auto folder=slash==log.npos?std::u16string{}:log.substr(0,slash+1);
    auto base=log.substr(slash==log.npos?0:slash+1);if(const auto dot=base.find_last_of(u'.');dot!=base.npos && dot)base.resize(dot);
    return std::pair{folder+u"LocaleMetaData",folder+u"LocaleMetaData\\"+base+u"_"+utf8_to_utf16(std::to_string(lcid))+u".MTA"};};
// Locale 0 表示呼叫執行緒的地區設定（GetThreadLocale），封存檔名、讀取路徑與 RenderingInfo 的 Culture 一致。
const auto md_default_lcid=[&](std::uint32_t lcid){
    if(lcid)return lcid;const auto value=static_cast<std::uint32_t>(nested_service(state,memory,"kernel32.dll","GetThreadLocale",{}));return value?value:0x409U;};
// 封存檔（本專案格式）："XMTA"、版本（1 或 2）、LCID、發行者數；每個發行者：名稱、GUID、發行者訊息識別碼、三張訊息表（數量＋識別碼＋文字）；
// 第 2 版另有傳統來源旗標與五個物件陣列（通道、層級、工作、作業碼、關鍵字：數量＋名稱、64 位元值、訊息識別碼、旗標、索引、GUID），
// 項目的訊息文字存於事件訊息表，資訊清單發行者讀回後與已安裝的中繼資料以相同方式查名稱。第 1 版的發行者一律視為傳統來源。
const auto md_put32=[](std::vector<std::uint8_t>& out,std::uint32_t value){for(unsigned i=0;i<4;++i)out.push_back(static_cast<std::uint8_t>(value>>(8*i)));};
const auto md_put_text=[&](std::vector<std::uint8_t>& out,const std::u16string& text){
    md_put32(out,static_cast<std::uint32_t>(text.size()));for(const auto c:text){out.push_back(static_cast<std::uint8_t>(c));out.push_back(static_cast<std::uint8_t>(c>>8));}};
const auto md_read_archive=[&](std::span<const std::uint8_t> bytes,const std::u16string& requested)->std::optional<EventPublisherMetadata>{
    constexpr std::array<std::uint8_t,4> magic{'X','M','T','A'};std::size_t at=0;
    const auto get=[&]{if(bytes.size()-at<4)throw EventError{13};const auto value=integer(bytes.subspan(at));at+=4;return value;};
    const auto get_text=[&]{
        const auto length=get();if(length>(bytes.size()-at)/2)throw EventError{13};std::u16string value;
        for(std::uint32_t i=0;i<length;++i,at+=2)value.push_back(static_cast<char16_t>(bytes[at]|(bytes[at+1]<<8)));return value;};
    if(bytes.size()<16 || !std::equal(magic.begin(),magic.end(),bytes.begin()))throw EventError{13};at=4;const auto version=get();if(version!=1 && version!=2)throw EventError{13};
    const auto lcid=get();const auto count=get();const auto wanted=md_fold(requested);
    for(std::uint32_t p=0;p<count;++p){
        EventPublisherMetadata md;md.name=get_text();if(bytes.size()-at<16)throw EventError{13};
        std::copy_n(bytes.begin()+static_cast<std::ptrdiff_t>(at),16,md.guid.begin());at+=16;md.message=get();
        for(auto& table:md.archive){const auto entries=get();if(entries>(bytes.size()-at)/8)throw EventError{13};for(std::uint32_t i=0;i<entries;++i){const auto id=get();table[id]=get_text();}}
        md.legacy=true;
        if(version==2){
            md.legacy=get()!=0;
            for(auto& array:md.arrays){
                const auto entries=get();if(entries>(bytes.size()-at)/40)throw EventError{13};
                for(std::uint32_t i=0;i<entries;++i){
                    EventMetadataItem item;item.name=get_text();const auto low=get();item.value=low|(std::uint64_t{get()}<<32);item.message=get();item.flags=get();item.index=get();
                    if(bytes.size()-at<16)throw EventError{13};std::copy_n(bytes.begin()+static_cast<std::ptrdiff_t>(at),16,item.guid.begin());at+=16;array.push_back(std::move(item));
                }
            }
        }
        if(md_fold(md.name)==wanted){md.archived=true;md.locale=lcid;return md;}
    }
    return std::nullopt;};
// winmeta 的標準值：層級（0 與 4 為 Information）、工作 0、作業碼與關鍵字名稱。
const auto md_standard=[](unsigned kind,std::uint64_t value)->std::optional<std::u16string>{
    if(kind==1)switch(value){case 0:case 4:return u"Information";case 1:return u"Critical";case 2:return u"Error";case 3:return u"Warning";case 5:return u"Verbose";default:return std::nullopt;}
    if(kind==2 && value==0)return u"None";
    if(kind==3)switch(value){case 0:return u"Info";case 1:return u"Start";case 2:return u"Stop";case 3:return u"DCStart";case 4:return u"DCStop";case 5:return u"Extension";
        case 6:return u"Reply";case 7:return u"Resume";case 8:return u"Suspend";case 9:return u"Send";case 240:return u"Receive";default:return std::nullopt;}
    if(kind==4)switch(value){case UINT64_C(0x1000000000000):return u"Response Time";case UINT64_C(0x2000000000000):return u"WDI Context";case UINT64_C(0x4000000000000):return u"WDI Diag";
        case UINT64_C(0x8000000000000):return u"SQM";case UINT64_C(0x10000000000000):return u"Audit Failure";case UINT64_C(0x20000000000000):return u"Audit Success";
        case UINT64_C(0x40000000000000):return u"Correlation Hint";case UINT64_C(0x80000000000000):return u"Classic";default:return std::nullopt;}
    return std::nullopt;};
// 名稱類訊息去掉結尾的換行與空白（訊息表的每則訊息以 CRLF 結尾）。
const auto md_trim=[](std::u16string text){while(!text.empty() && (text.back()==u'\r' || text.back()==u'\n' || text.back()==u' '))text.pop_back();return text;};
const auto md_item_text=[&](const EventPublisherMetadata* publisher,unsigned kind,std::uint64_t value)->std::optional<std::u16string>{
    if(publisher && !publisher->legacy)for(const auto& item:publisher->arrays[kind])if(item.value==value){
        if(item.message!=0xffffffffU)if(auto text=md_message(*publisher,0,item.message))return md_trim(*text);
        break;}
    return md_standard(kind,value);};
// 參數訊息（%%n）：發行者的參數檔，找不到時用系統錯誤訊息（傳統事件來源沒有 ParameterMessageFile 時的預設）。
const auto md_parameter=[&](const EventPublisherMetadata* publisher,std::uint32_t id)->std::optional<std::u16string>{
    if(publisher)if(auto text=md_message(*publisher,1,id))return text;
    auto text=windows_error_message(id);if(!text.empty())return text;return std::nullopt;};
const auto md_parameter_end=[](std::u16string_view text,std::size_t first){std::size_t end=first;while(end<text.size() && end-first<10 && text[end]>=u'0' && text[end]<=u'9')++end;return end;};
const auto md_number=[](std::u16string_view digits){std::uint64_t id=0;for(const auto c:digits)id=id*10+static_cast<std::uint64_t>(c-u'0');return id;};
// 插入值中的 %%n 換成參數訊息。
const auto md_parameters=[&](const EventPublisherMetadata* publisher,std::u16string_view text,std::uint32_t& failure){
    std::u16string out;
    for(std::size_t i=0;i<text.size();++i){
        if(text[i]==u'%' && i+2<text.size() && text[i+1]==u'%' && text[i+2]>=u'0' && text[i+2]<=u'9'){
            const auto end=md_parameter_end(text,i+2);const auto id=md_number(text.substr(i+2,end-i-2));
            std::optional<std::u16string> found;if(id<=UINT32_MAX)found=md_parameter(publisher,static_cast<std::uint32_t>(id));
            if(found)out+=*found;else{if(!failure)failure=15030;out.append(text.substr(i,end-i));}
            i=end-1;continue;
        }
        out.push_back(text[i]);
    }
    return out;};
// 訊息排版（與 FormatMessage 相同的逸出規則）：%1～%99（可帶 !格式!，值已轉成文字）插入值、%%n 參數訊息、%n 換行、%r、%t、%b、
// %0 結束，其餘 %x 輸出 x。找不到的插入保留原文並回報 ERROR_EVT_UNRESOLVED_VALUE_INSERT／PARAMETER_INSERT。
const auto md_format=[&](const EventPublisherMetadata* publisher,std::u16string_view text,const std::vector<std::u16string>& inserts,std::uint32_t& failure){
    std::u16string out;
    for(std::size_t i=0;i<text.size();++i){
        const auto c=text[i];if(c!=u'%'){out.push_back(c);continue;}
        if(i+1==text.size()){out.push_back(c);break;}
        const auto next=text[++i];
        if(next==u'0')break;
        if(next>=u'1' && next<=u'9'){
            const auto start=i-1;unsigned index=static_cast<unsigned>(next-u'0');
            if(i+1<text.size() && text[i+1]>=u'0' && text[i+1]<=u'9')index=index*10+static_cast<unsigned>(text[++i]-u'0');
            if(i+1<text.size() && text[i+1]==u'!')if(const auto close=text.find(u'!',i+2);close!=text.npos)i=close;
            if(index<=inserts.size())out+=md_parameters(publisher,inserts[index-1],failure);
            else{if(!failure)failure=15029;out.append(text.substr(start,i-start+1));}
        }else if(next==u'%' && i+1<text.size() && text[i+1]>=u'0' && text[i+1]<=u'9'){
            const auto end=md_parameter_end(text,i+1);const auto id=md_number(text.substr(i+1,end-i-1));
            std::optional<std::u16string> found;if(id<=UINT32_MAX)found=md_parameter(publisher,static_cast<std::uint32_t>(id));
            if(found)out+=*found;else{if(!failure)failure=15030;out.append(text.substr(i-1,end-i+1));}
            i=end-1;
        }else if(next==u'n')out+=u"\r\n";
        else if(next==u'r')out.push_back(u'\r');
        else if(next==u't')out.push_back(u'\t');
        else if(next==u'b')out.push_back(u' ');
        else out.push_back(next);
    }
    return out;};
// 事件訊息的原文：資訊清單事件依事件定義的訊息識別碼，傳統事件以完整事件識別碼（含嚴重性與客戶位元）查詢。
const auto md_event_text=[&](const EventPublisherMetadata& publisher,const EventRecord& record)->std::optional<std::u16string>{
    const auto event_id=integer(std::span(record.bytes).subspan(20));
    if(!publisher.legacy)for(const auto& definition:publisher.events)
        if(definition.id==(event_id&0xffffU) && definition.message!=0xffffffffU)if(auto text=md_message(publisher,0,definition.message))return text;
    return md_message(publisher,0,event_id);};
const auto md_parameter_ids=[&](std::u16string_view text,std::set<std::uint32_t>& ids){
    for(std::size_t i=0;i+2<text.size();++i){
        if(text[i]!=u'%' || text[i+1]!=u'%' || text[i+2]<u'0' || text[i+2]>u'9')continue;
        const auto end=md_parameter_end(text,i+2);const auto id=md_number(text.substr(i+2,end-i-2));if(id<=UINT32_MAX)ids.insert(static_cast<std::uint32_t>(id));i=end-1;
    }};
// UInt32／Int32 陣列與 GUID 的 EVT_VARIANT（資料接在 16 位元組表頭之後）；緩衝不足時回 ERROR_INSUFFICIENT_BUFFER 並寫入所需大小。
const auto md_emit=[&](std::vector<std::uint8_t> output,std::uint64_t buffer,std::uint32_t size,std::uint64_t used){
    if(!used)throw EventError{87};memory.store(GuestAddress{used},32,output.size());
    if(size<output.size() || !buffer)throw EventError{122};memory.write(GuestAddress{buffer},output);};
const auto md_numbers=[&](std::uint32_t type,const std::vector<std::uint32_t>& numbers,std::uint64_t buffer,std::uint32_t size,std::uint64_t used){
    std::vector<std::uint8_t> output(16+numbers.size()*4);const auto pointer=numbers.empty()?0:buffer+16;
    for(unsigned b=0;b<8;++b)output[b]=static_cast<std::uint8_t>(pointer>>(8*b));
    put(output,8,static_cast<std::uint32_t>(numbers.size()));put(output,12,type);for(std::size_t i=0;i<numbers.size();++i)put(output,16+i*4,numbers[i]);
    md_emit(std::move(output),buffer,size,used);};
const auto md_guid=[&](const std::array<std::uint8_t,16>& guid,std::uint64_t buffer,std::uint32_t size,std::uint64_t used){
    if(std::all_of(guid.begin(),guid.end(),[](std::uint8_t b){return b==0;})){write_variant(0,0,nullptr,buffer,size,used);return;}
    std::vector<std::uint8_t> output(32);const auto pointer=buffer+16;for(unsigned b=0;b<8;++b)output[b]=static_cast<std::uint8_t>(pointer>>(8*b));
    put(output,12,15);std::copy(guid.begin(),guid.end(),output.begin()+16);md_emit(std::move(output),buffer,size,used);};
const auto md_text_property=[&](const std::u16string& value,std::uint64_t buffer,std::uint32_t size,std::uint64_t used){
    if(value.empty()){write_variant(0,0,nullptr,buffer,size,used);return;}const std::vector<std::u16string> strings{value};write_variant(1,0,&strings,buffer,size,used);};
// 呼叫端提供的插入值（EVT_VARIANT）轉成文字；陣列與 handle 不能當插入值。
const auto md_variant_text=[&](std::uint64_t at)->std::u16string{
    const auto raw=memory.load(GuestAddress{at},64);const auto pointer=memory.load(GuestAddress{at},bits);
    const auto count=static_cast<std::uint32_t>(memory.load(GuestAddress{at+8},32));const auto type=static_cast<std::uint32_t>(memory.load(GuestAddress{at+12},32));
    const auto decimal=[](auto value){return utf8_to_utf16(std::to_string(value));};
    const auto floating=[](double value){char buffer[64];std::snprintf(buffer,sizeof buffer,"%g",value);return utf8_to_utf16(buffer);};
    const auto hexadecimal=[](std::uint64_t value){char buffer[24];std::snprintf(buffer,sizeof buffer,"0x%llx",static_cast<unsigned long long>(value));return utf8_to_utf16(buffer);};
    const auto iso=[&](std::uint64_t filetime)->std::u16string{
        const auto seconds=static_cast<std::int64_t>(filetime/10000000U)-INT64_C(11644473600);const std::time_t when=static_cast<std::time_t>(seconds);std::tm utc{};
        if(!gmtime_r(&when,&utc))return decimal(filetime);char buffer[48];
        std::snprintf(buffer,sizeof buffer,"%04d-%02d-%02dT%02d:%02d:%02d.%07lluZ",utc.tm_year+1900,utc.tm_mon+1,utc.tm_mday,utc.tm_hour,utc.tm_min,utc.tm_sec,static_cast<unsigned long long>(filetime%10000000U));
        return utf8_to_utf16(buffer);};
    if(type&0x80U)throw EventError{87};
    switch(type){
    case 0:return {};
    case 1:case 35:return pointer?read_utf16(memory,GuestAddress{pointer},65536):std::u16string{};
    case 2:return pointer?ansi_to_utf16_lossy(read_ansi(memory,pointer,65536)):std::u16string{};
    case 3:return decimal(static_cast<int>(static_cast<std::int8_t>(raw)));
    case 4:return decimal(static_cast<unsigned>(static_cast<std::uint8_t>(raw)));
    case 5:return decimal(static_cast<int>(static_cast<std::int16_t>(raw)));
    case 6:return decimal(static_cast<unsigned>(static_cast<std::uint16_t>(raw)));
    case 7:return decimal(static_cast<std::int32_t>(raw));
    case 8:return decimal(static_cast<std::uint32_t>(raw));
    case 9:return decimal(static_cast<std::int64_t>(raw));
    case 10:return decimal(raw);
    case 11:{const auto word=static_cast<std::uint32_t>(raw);float value{};std::memcpy(&value,&word,4);return floating(static_cast<double>(value));}
    case 12:{double value{};std::memcpy(&value,&raw,8);return floating(value);}
    case 13:return static_cast<std::uint32_t>(raw)?u"true":u"false";
    case 14:{
        if(count>65536 || (count && !pointer))throw EventError{87};std::vector<std::uint8_t> bytes(count);if(count)memory.read(GuestAddress{pointer},bytes);
        constexpr char16_t digits[]=u"0123456789ABCDEF";std::u16string out;for(const auto b:bytes){out.push_back(digits[b>>4]);out.push_back(digits[b&15]);}return out;}
    case 15:{if(!pointer)return {};WindowsGuid guid{};memory.read(GuestAddress{pointer},guid);return windows_guid_text(guid);}
    case 16:return decimal(x86_?std::uint64_t{static_cast<std::uint32_t>(raw)}:raw);
    case 17:return iso(raw);
    case 18:{
        if(!pointer)return {};std::array<std::uint8_t,16> fields{};memory.read(GuestAddress{pointer},fields);
        const auto field=[&](unsigned index){return static_cast<unsigned>(fields[index*2]|(fields[index*2+1]<<8));};
        char buffer[48];std::snprintf(buffer,sizeof buffer,"%04u-%02u-%02uT%02u:%02u:%02u.%07uZ",field(0),field(1),field(3),field(4),field(5),field(6),field(7)*10000U);return utf8_to_utf16(buffer);}
    case 19:{
        if(!pointer)return {};std::array<std::uint8_t,8> head{};memory.read(GuestAddress{pointer},head);if(head[0]!=1 || head[1]>15)throw EventError{87};
        std::uint64_t authority=0;for(unsigned i=2;i<8;++i)authority=(authority<<8)|head[i];std::string sid="S-1-"+std::to_string(authority);
        for(unsigned i=0;i<head[1];++i)sid+="-"+std::to_string(memory.load(GuestAddress{pointer+8+i*4U},32));return utf8_to_utf16(sid);}
    case 20:return hexadecimal(static_cast<std::uint32_t>(raw));
    case 21:return hexadecimal(raw);
    default:throw EventError{87};
    }};
const auto md_xml_escape=[](const std::string& text){std::string out;for(const auto c:text){if(c=='&')out+="&amp;";else if(c=='<')out+="&lt;";else if(c=='>')out+="&gt;";else if(c=='\'')out+="&apos;";else if(c=='"')out+="&quot;";else out.push_back(c);}return out;};
const auto md_culture=[&](std::uint32_t lcid)->std::string{
    const auto buffer=md_scratch.allocate(200);if(!buffer)throw EventError{8};
    if(static_cast<std::uint32_t>(nested_service(state,memory,"kernel32.dll","LCIDToLocaleName",{md_default_lcid(lcid),buffer,85,0})))return utf16_to_utf8(read_utf16(memory,GuestAddress{buffer},85));
    return "en-US";};

if(symbol=="EvtOpenPublisherEnum"){
    // (Session, Flags)：已安裝的資訊清單發行者與傳統事件來源，依名稱排序（不分大小寫）。
    session(arg(0));if(md_u32(1))throw EventError{87};
    EventChannelEnum enumeration;for(const auto& [lowered,display]:md_names()){(void)lowered;enumeration.names.push_back(display);}
    const auto handle=new_handle();logs.publisher_enums.emplace(handle,std::move(enumeration));result=handle;
}else if(symbol=="EvtOpenPublisherMetadata"){
    // (Session, PublisherId, LogFilePath, Locale, Flags)：LogFilePath 指定時改讀 EvtArchiveExportedLog 產生的 LocaleMetaData（本機不需安裝發行者）。
    session(arg(0));if(md_u32(4) || !arg(1))throw EventError{87};
    const auto wanted=string(arg(1));if(wanted.empty())throw EventError{87};const auto locale=md_u32(3);
    EventPublisherMetadata md;
    if(arg(2)){
        const auto [folder,file]=md_archive_path(string(arg(2)),md_default_lcid(locale));(void)folder;
        auto opened=filesystem_.open_reader(utf16_to_utf8(file));if(opened.error)throw EventError{opened.error};
        if(opened.metadata.size>32*1024*1024)throw EventError{13};std::vector<std::uint8_t> bytes(static_cast<std::size_t>(opened.metadata.size));
        const auto read=opened.file->read(bytes,0);if(read.error)throw EventError{read.error};bytes.resize(static_cast<std::size_t>(read.bytes));
        auto loaded=md_read_archive(bytes,wanted);if(!loaded)throw EventError{15002};md=std::move(*loaded);
    }else md=md_open(wanted,locale);
    const auto handle=new_handle();logs.publishers.emplace(handle,std::move(md));result=handle;
}else if(symbol=="EvtGetPublisherMetadataProperty"){
    // (PublisherMetadata, PropertyId, Flags, BufferSize, Buffer, BufferUsed)：陣列屬性回傳物件陣列 handle（先確認緩衝足夠再建立，避免洩漏）；
    // 陣列項目的屬性（路徑、名稱、值、訊息識別碼等）只能經 EvtGetObjectArrayProperty 取得。
    const auto found=logs.publishers.find(arg(0));if(found==logs.publishers.end())throw EventError{6};if(md_u32(2))throw EventError{87};
    const auto id=md_u32(1);const auto size=md_u32(3);const auto& md=found->second;
    switch(id){
    case 0:md_guid(md.guid,arg(4),size,arg(5));break;
    case 1:md_text_property(md.resource_file,arg(4),size,arg(5));break;
    case 2:md_text_property(md.parameter_file,arg(4),size,arg(5));break;
    case 3:md_text_property(md.message_file,arg(4),size,arg(5));break;
    case 4:md_text_property(md.help_link,arg(4),size,arg(5));break;
    case 5:write_variant(8,md.message,nullptr,arg(4),size,arg(5));break;
    case 6:case 12:case 16:case 21:case 25:{
        if(!arg(5))throw EventError{87};memory.store(GuestAddress{arg(5)},32,16);if(size<16 || !arg(4))throw EventError{122};
        memory.check(GuestAddress{arg(4)},16,Access::Write);
        const auto kind=id==6?0U:id==12?1U:id==16?2U:id==21?3U:4U;const auto handle=new_handle();
        logs.object_arrays.emplace(handle,EventObjectArray{kind,md.arrays[kind]});write_variant(32,handle,nullptr,arg(4),size,arg(5));break;}
    default:throw EventError{87};
    }
    result=1;
}else if(symbol=="EvtGetObjectArraySize"){
    const auto found=logs.object_arrays.find(arg(0));if(found==logs.object_arrays.end())throw EventError{6};if(!arg(1))throw EventError{87};
    memory.store(GuestAddress{arg(1)},32,found->second.items.size());result=1;
}else if(symbol=="EvtGetObjectArrayProperty"){
    // (ObjectArray, PropertyId, ArrayIndex, Flags, BufferSize, Buffer, BufferUsed)：屬性必須屬於陣列的種類；作業碼的值高字組為作業碼、低字組為所屬工作。
    const auto found=logs.object_arrays.find(arg(0));if(found==logs.object_arrays.end())throw EventError{6};if(md_u32(3))throw EventError{87};
    const auto id=md_u32(1),index=md_u32(2),size=md_u32(4);const auto& objects=found->second;
    constexpr std::array<std::uint32_t,5> first{7,13,17,22,26},last{11,15,20,24,28};
    if(index>=objects.items.size() || id<first[objects.kind] || id>last[objects.kind])throw EventError{87};
    const auto& item=objects.items[index];const auto field=id-first[objects.kind];
    if(field==0){md_text_property(item.name,arg(5),size,arg(6));result=1;}
    else if(objects.kind==0){const std::array<std::uint64_t,4> values{item.index,item.value,item.flags,item.message};write_variant(8,values[field-1],nullptr,arg(5),size,arg(6));result=1;}
    else if(objects.kind==2 && field==1){md_guid(item.guid,arg(5),size,arg(6));result=1;}
    else{
        const bool message=(objects.kind==2 && field==3) || (objects.kind!=2 && field==2);
        if(message)write_variant(8,item.message,nullptr,arg(5),size,arg(6));
        else write_variant(objects.kind==4?10U:8U,item.value,nullptr,arg(5),size,arg(6));
        result=1;
    }
}else if(symbol=="EvtOpenEventMetadataEnum"){
    // (PublisherMetadata, Flags)：資訊清單的事件定義；傳統事件來源沒有事件定義（第一次 EvtNextEventMetadata 即為 ERROR_NO_MORE_ITEMS）。
    const auto found=logs.publishers.find(arg(0));if(found==logs.publishers.end())throw EventError{6};if(md_u32(1))throw EventError{87};
    EventMetadataEnum enumeration{found->second.events,0};const auto handle=new_handle();logs.metadata_enums.emplace(handle,std::move(enumeration));result=handle;
}else if(symbol=="EvtNextEventMetadata"){
    const auto found=logs.metadata_enums.find(arg(0));if(found==logs.metadata_enums.end())throw EventError{6};if(md_u32(1))throw EventError{87};
    auto& enumeration=found->second;if(enumeration.position>=enumeration.events.size())throw EventError{259};
    const auto handle=new_handle();logs.event_metadata.emplace(handle,enumeration.events[enumeration.position]);++enumeration.position;result=handle;
}else if(symbol=="EvtGetEventMetadataProperty"){
    // (EventMetadata, PropertyId, Flags, BufferSize, Buffer, BufferUsed)：識別碼、版本、通道、層級、作業碼、工作、關鍵字（UInt64）、訊息識別碼、範本 XML。
    const auto found=logs.event_metadata.find(arg(0));if(found==logs.event_metadata.end())throw EventError{6};if(md_u32(2))throw EventError{87};
    const auto id=md_u32(1);const auto size=md_u32(3);const auto& definition=found->second;
    if(id<=5 || id==7){const std::array<std::uint32_t,8> values{definition.id,definition.version,definition.channel,definition.level,definition.opcode,definition.task,0,definition.message};
        write_variant(8,values[id],nullptr,arg(4),size,arg(5));}
    else if(id==6)write_variant(10,definition.keywords,nullptr,arg(4),size,arg(5));
    else if(id==8)md_text_property(definition.template_xml,arg(4),size,arg(5));
    else throw EventError{87};
    result=1;
}else if(symbol=="EvtGetEventInfo"){
    // (Event, PropertyId, BufferSize, Buffer, BufferUsed)：EvtEventQueryIDs（Int32 陣列；只支援單一路徑的查詢，編號固定為 0）、EvtEventPath（查詢的路徑）。
    const auto found=logs.events.find(arg(0));if(found==logs.events.end())throw EventError{6};const auto id=md_u32(1);const auto size=md_u32(2);
    if(id==0)md_numbers(0x87,{0},arg(3),size,arg(4));
    else if(id==1){
        std::u16string path=found->second.channel;
        if(const auto query=logs.queries.find(found->second.parent);query!=logs.queries.end() && !query->second.names.empty())path=query->second.names.front();
        md_text_property(path,arg(3),size,arg(4));
    }else throw EventError{87};
    result=1;
}else if(symbol=="EvtGetQueryInfo"){
    // (QueryOrSubscription, PropertyId, BufferSize, Buffer, BufferUsed)：EvtQueryNames（字串陣列）、EvtQueryStatuses（每個路徑的狀態，UInt32 陣列）。
    std::vector<std::u16string> names;
    if(const auto query=logs.queries.find(arg(0));query!=logs.queries.end())names=query->second.names;
    else if(const auto subscription=logs.subscriptions.find(arg(0));subscription!=logs.subscriptions.end())names={subscription->second.display};
    else throw EventError{6};
    const auto id=md_u32(1);const auto size=md_u32(2);
    if(id==0)write_variant(0x81,0,&names,arg(3),size,arg(4));
    else if(id==1)md_numbers(0x88,std::vector<std::uint32_t>(names.size(),0),arg(3),size,arg(4));
    else throw EventError{87};
    result=1;
}else if(symbol=="EvtFormatMessage"){
    // (PublisherMetadata, Event, MessageId, ValueCount, Values, Flags, BufferSize, Buffer, BufferUsed)：Flags 為 Event 1、Level 2、Task 3、Opcode 4、
    // Keyword 5（多字串，以兩個 NUL 結尾）、Channel 6、Provider 7、Id 8、Xml 9（事件 XML 加上 RenderingInfo）。沒有發行者時只能排版 winmeta 的標準值
    // 與標準通道。自訂插入值只用於 Event、Id、Xml。大小以字元計（含結尾 NUL）；插入找不到時仍寫出排版結果，回 FALSE 與 15029／15030。
    const auto flags=md_u32(5);if(!flags || flags>9 || !arg(8))throw EventError{87};
    std::optional<EventPublisherMetadata> publisher;
    if(arg(0)){const auto found=logs.publishers.find(arg(0));if(found==logs.publishers.end())throw EventError{6};publisher=found->second;}
    std::optional<EventRecord> record;
    if(arg(1)){const auto found=logs.events.find(arg(1));if(found==logs.events.end())throw EventError{6};record=found->second;if(record->bytes.size()<60)throw EventError{1500};}
    const EventPublisherMetadata* meta=publisher?&*publisher:nullptr;
    const auto value_count=md_u32(3);
    if(flags==8){if(!meta)throw EventError{87};}else if(!record)throw EventError{87};
    if((value_count || arg(4)) && flags!=1 && flags!=8 && flags!=9)throw EventError{87};
    if((value_count!=0)!=(arg(4)!=0) || value_count>1024)throw EventError{87};
    std::optional<DecodedEvent> decoded;if(record)decoded=decode_event(*record);
    std::vector<std::u16string> inserts;
    if(value_count)for(std::uint32_t i=0;i<value_count;++i)inserts.push_back(md_variant_text(arg(4)+std::uint64_t{i}*16));
    else if(decoded)for(const auto& value:decoded->user)if(value.type==1)inserts.push_back(md_utf16(value));
    const auto event_type=record?static_cast<std::uint32_t>(record->bytes[24]|(record->bytes[25]<<8)):0U;
    const auto category=record?static_cast<std::uint32_t>(record->bytes[28]|(record->bytes[29]<<8)):0U;
    const auto level=decoded?decoded->system[4].number:0;
    const auto keywords=event_type==8?UINT64_C(0x20000000000000):event_type==16?UINT64_C(0x10000000000000):UINT64_C(0x80000000000000);
    const auto log_name=record?record->channel:std::u16string{};
    // 單一部分的文字；找不到時回 nullopt 並設定 failure（15027）。
    const auto part=[&](std::uint32_t which,std::uint32_t& failure)->std::optional<std::u16string>{
        std::optional<std::u16string> text;
        if(which==1){if(meta)if(const auto message=md_event_text(*meta,*record))text=md_format(meta,*message,inserts,failure);}
        else if(which==2)text=md_item_text(meta,1,level);
        else if(which==3){
            if(category==0)text=u"None";
            else if(meta && meta->legacy){if(auto message=md_message(*meta,2,category))text=md_trim(*message);}
            else if(meta)text=md_item_text(meta,2,category);
        }else if(which==4)text=md_item_text(meta,3,0);
        else if(which==6){
            if(meta){
                for(const auto& item:meta->arrays[0])if(lower(item.name)==lower(log_name) && item.message!=0xffffffffU)if(auto message=md_message(*meta,0,item.message)){text=md_trim(*message);break;}
                if(!text)text=log_name;
            }else if(!builtin_channel(lower(log_name)).empty())text=log_name;
        }else if(which==7 && meta){
            if(meta->message!=0xffffffffU)if(auto message=md_message(*meta,0,meta->message))text=md_trim(*message);
            if(!text)text=meta->name;
        }
        if(!text && !failure)failure=15027;
        return text;};
    const auto keyword_names=[&]{
        std::vector<std::u16string> names;
        for(unsigned bit=0;bit<64;++bit){const auto mask=std::uint64_t{1}<<bit;if(!(keywords&mask))continue;if(auto name=md_item_text(meta,4,mask))names.push_back(std::move(*name));}
        return names;};
    std::u16string output;std::uint32_t failure=0;
    if(flags==8){
        const auto message=md_message(*meta,0,md_u32(2));if(!message)throw EventError{15028};output=md_format(meta,*message,inserts,failure);
    }else if(flags==5){
        for(const auto& name:keyword_names()){output+=name;output.push_back(u'\0');}
        if(output.empty())output.push_back(u'\0');
    }else if(flags==9){
        auto xml=decoded->xml;const auto open=xml.find('>');const auto close=xml.rfind("</Event>");if(open==xml.npos || close==xml.npos)throw EventError{1500};
        std::string info="<RenderingInfo Culture='"+md_xml_escape(md_culture(meta?meta->locale:0))+"'>";
        constexpr std::array<std::pair<std::uint32_t,const char*>,6> parts{{{1,"Message"},{2,"Level"},{3,"Task"},{4,"Opcode"},{6,"Channel"},{7,"Provider"}}};
        for(const auto& [which,element]:parts){
            std::uint32_t missing=0;const auto text=part(which,missing);
            if(which==1 && (missing==15029 || missing==15030))failure=missing;
            if(text)info+=std::string("<")+element+">"+md_xml_escape(utf16_to_utf8(*text))+"</"+element+">";
        }
        info+="<Keywords>";for(const auto& name:keyword_names())info+="<Keyword>"+md_xml_escape(utf16_to_utf8(name))+"</Keyword>";info+="</Keywords></RenderingInfo>";
        xml.insert(close,info);xml.insert(open," xmlns=\"http://schemas.microsoft.com/win/2004/08/events/event\"");output=utf8_to_utf16(xml);
    }else{
        const auto text=part(flags,failure);if(!text)throw EventError{failure};output=*text;
    }
    memory.store(GuestAddress{arg(8)},32,output.size()+1);
    if(md_u32(6)<output.size()+1 || !arg(7))throw EventError{122};
    std::vector<std::uint8_t> bytes;bytes.reserve(output.size()*2+2);
    for(const auto c:output){bytes.push_back(static_cast<std::uint8_t>(c));bytes.push_back(static_cast<std::uint8_t>(c>>8));}
    bytes.push_back(0);bytes.push_back(0);memory.write(GuestAddress{arg(7)},bytes);
    if(failure)throw EventError{failure};
    result=1;
}else if(symbol=="EvtArchiveExportedLog"){
    // EvtArchiveExportedLog (Session, LogFilePath, Locale, Flags)：把匯出記錄中各發行者用到的事件訊息、參數訊息與類別訊息依地區設定存進
    // LocaleMetaData，之後指定 LogFilePath 的 EvtOpenPublisherMetadata 可在沒有安裝發行者的電腦上排版。資訊清單發行者另存通道、層級、工作、
    // 作業碼與關鍵字陣列及其訊息，讀回後與已安裝的中繼資料排出相同的名稱。本機沒有安裝的發行者略過。
    session(arg(0));if(md_u32(3) || !arg(1))throw EventError{87};
    const auto path=string(arg(1));const auto records=file_records(path);const auto lcid=md_default_lcid(md_u32(2));
    std::map<std::u16string,std::pair<EventPublisherMetadata,EventPublisherMetadata>> archived;std::set<std::u16string> missing;
    for(const auto& record:records){
        if(record.bytes.size()<60)throw EventError{1500};
        const auto decoded=decode_event(record);const auto provider=md_utf16(decoded.system[0]);const auto key=md_fold(provider);
        if(missing.contains(key))continue;
        auto found=archived.find(key);
        if(found==archived.end()){
            EventPublisherMetadata live;
            try{live=md_open(provider,lcid);}catch(const EventError& error){if(error.code!=15002)throw;missing.insert(key);continue;}
            EventPublisherMetadata saved;saved.name=live.name;saved.guid=live.guid;saved.message=live.message;saved.legacy=live.legacy;
            if(live.message!=0xffffffffU)if(auto text=md_message(live,0,live.message))saved.archive[0][live.message]=*text;
            if(!live.legacy){
                saved.arrays=live.arrays;
                for(const auto& array:live.arrays)for(const auto& item:array)
                    if(item.message!=0xffffffffU && !saved.archive[0].contains(item.message))if(auto text=md_message(live,0,item.message))saved.archive[0][item.message]=*text;
            }
            found=archived.emplace(key,std::pair{std::move(live),std::move(saved)}).first;
        }
        const auto& live=found->second.first;auto& saved=found->second.second;
        std::set<std::uint32_t> parameters;
        if(const auto text=md_event_text(live,record)){saved.archive[0][integer(std::span(record.bytes).subspan(20))]=*text;md_parameter_ids(*text,parameters);}
        for(const auto& value:decoded.user)if(value.type==1)md_parameter_ids(md_utf16(value),parameters);
        if(const auto category=static_cast<std::uint32_t>(record.bytes[28]|(record.bytes[29]<<8)))if(auto text=md_message(live,2,category))saved.archive[2][category]=*text;
        for(const auto id:parameters)if(auto text=md_parameter(&live,id))saved.archive[1][id]=*text;
    }
    std::vector<std::uint8_t> out{'X','M','T','A'};md_put32(out,2);md_put32(out,lcid);md_put32(out,static_cast<std::uint32_t>(archived.size()));
    for(const auto& [key,entry]:archived){
        (void)key;const auto& saved=entry.second;md_put_text(out,saved.name);out.insert(out.end(),saved.guid.begin(),saved.guid.end());md_put32(out,saved.message);
        for(const auto& table:saved.archive){md_put32(out,static_cast<std::uint32_t>(table.size()));for(const auto& [id,text]:table){md_put32(out,id);md_put_text(out,text);}}
        md_put32(out,saved.legacy?1U:0U);
        for(const auto& array:saved.arrays){
            md_put32(out,static_cast<std::uint32_t>(array.size()));
            for(const auto& item:array){
                md_put_text(out,item.name);md_put32(out,static_cast<std::uint32_t>(item.value));md_put32(out,static_cast<std::uint32_t>(item.value>>32));
                md_put32(out,item.message);md_put32(out,item.flags);md_put32(out,item.index);out.insert(out.end(),item.guid.begin(),item.guid.end());
            }
        }
    }
    const auto [folder,file]=md_archive_path(path,lcid);
    if(const auto error=filesystem_.create_directory(utf16_to_utf8(folder));error && error!=183)throw EventError{error};
    auto opened=filesystem_.open_host(utf16_to_utf8(file),0x40000000U,2,0x80,0);if(opened.error)throw EventError{opened.error};
    const auto written=opened.file->write(out,0);if(written.error)throw EventError{written.error};if(written.bytes!=out.size())throw EventError{112};
    if(const auto flushed=opened.file->flush())throw EventError{flushed};
    result=1;
}else{
#include "windows_tdh.inc"
}
}
