// prntvpt.dll（prntvpt.h）：Print Schema 第 1 版的 PrintTicket／PrintCapabilities 與 DEVMODEW 互轉。
// 印表機就是 winspool 的「Win64 PDF」；可用紙張沿用 spooler 的表單表（printer_forms，含使用者以 AddForm 新增者），
// DEVMODE 的解析與產生沿用 read_printer_settings／printer_devmode，預設值沿用 SetPrinter 設定的 printing_->defaults。
// 串流以客體 IStream::Read／Write 從目前位置讀寫（UTF-8 XML）；XML 以 libxml2 解析（不載入 DTD、不連網，含 DOCTYPE 的文件視為格式錯誤）。
// 支援的功能：PageMediaSize、PageOrientation、PageOutputColor、PageResolution（96 dpi）、DocumentCollate、JobCopiesAllDocuments（1～99）；
// 驗證時無法支援的要求改成最接近的選項並回 S_PT_CONFLICT_RESOLVED。
namespace print_ticket {
constexpr const char* psf="http://schemas.microsoft.com/windows/2003/08/printing/printschemaframework";
constexpr const char* psk="http://schemas.microsoft.com/windows/2003/08/printing/printschemakeywords";
// 沒有公開關鍵字的表單（使用者表單 256 以上）以私有命名空間的 Form<紙張代碼> 命名。
constexpr const char* forms_ns="urn:x64arm:printing:forms";
constexpr std::uint32_t e_invalidarg=0x80070057U,e_handle=0x80070006U,e_outofmemory=0x8007000eU,e_fail=0x80004005U,
    ticket_format=0x80040003U,delta_format=0x80040005U,no_conflict=0x00040001U,conflict_resolved=0x00040002U,
    invalid_printer=0x80070709U,medium_full=0x80030070U;
struct MediaKeyword {unsigned paper;const char* name;unsigned width,height;};
// Print Schema 的 PageMediaSize 關鍵字、DMPAPER 代碼與尺寸（微米）。
constexpr MediaKeyword media[]{
    {1,"NorthAmericaLetter",215900,279400},{5,"NorthAmericaLegal",215900,355600},{7,"NorthAmericaExecutive",184150,266700},
    {6,"NorthAmericaStatement",139700,215900},{3,"NorthAmericaTabloid",279400,431800},{8,"ISOA3",297000,420000},
    {9,"ISOA4",210000,297000},{11,"ISOA5",148000,210000},{70,"ISOA6",105000,148000},{12,"JISB4",257000,364000},
    {13,"JISB5",182000,257000},{20,"NorthAmericaNumber10Envelope",104775,241300},{27,"ISODLEnvelope",110000,220000},
    {28,"ISOC5Envelope",162000,229000},{43,"JapanHagakiPostcard",100000,148000}};
// PrintTicket 中解析出的要求；沒有出現的功能保持 nullopt。
struct Request {
    std::optional<std::string> media_ns,media_name;std::optional<unsigned> media_width,media_height;bool media{};
    std::optional<std::string> orientation,color,collate;std::optional<std::int64_t> copies;
};
struct Document {
    xmlDocPtr doc{};
    ~Document(){if(doc)xmlFreeDoc(doc);}
};
bool is(const xmlNode* node,const char* ns,const char* local){
    return node && node->type==XML_ELEMENT_NODE && node->ns && node->ns->href && !std::strcmp(reinterpret_cast<const char*>(node->ns->href),ns) &&
           !std::strcmp(reinterpret_cast<const char*>(node->name),local);
}
std::string attribute(xmlNode* node,const char* name){
    xmlChar* value=xmlGetNoNsProp(node,reinterpret_cast<const xmlChar*>(name));
    std::string out=value?reinterpret_cast<const char*>(value):"";if(value)xmlFree(value);return out;
}
// QName 屬性值依元素範圍內的命名空間宣告解析成 {命名空間 URI, 本地名稱}；前置詞未宣告時為 nullopt。
std::optional<std::pair<std::string,std::string>> qname(xmlDoc* doc,xmlNode* node,const std::string& value){
    const auto colon=value.find(':');
    const auto prefix=colon==value.npos?std::string{}:value.substr(0,colon);
    const auto local=colon==value.npos?value:value.substr(colon+1);
    if(local.empty() || local.find(':')!=local.npos)return std::nullopt;
    const xmlNs* ns=xmlSearchNs(doc,node,prefix.empty()?nullptr:reinterpret_cast<const xmlChar*>(prefix.c_str()));
    if(!ns && !prefix.empty())return std::nullopt;
    return std::pair{ns && ns->href?std::string(reinterpret_cast<const char*>(ns->href)):std::string{},local};
}
bool keyword(const std::optional<std::pair<std::string,std::string>>& name,const char* local){return name && name->first==psk && name->second==local;}
std::optional<std::int64_t> integer(xmlNode* value){
    xmlChar* text=xmlNodeGetContent(value);if(!text)return std::nullopt;
    std::string s=reinterpret_cast<const char*>(text);xmlFree(text);
    const auto first=s.find_first_not_of(" \t\r\n"),last=s.find_last_not_of(" \t\r\n");if(first==s.npos)return std::nullopt;
    std::int64_t out{};const auto* begin=s.data()+first;const auto* end=s.data()+last+1;
    const auto [at,error]=std::from_chars(begin,end,out);if(error!=std::errc{} || at!=end)return std::nullopt;return out;
}
xmlNode* first_value(xmlNode* parent){for(auto* c=parent->children;c;c=c->next)if(is(c,psf,"Value"))return c;return nullptr;}
// 解析 PrintTicket；格式錯誤（不是 XML、根元素不是第 1 版 psf:PrintTicket、名稱無法解析）回 nullopt。
std::optional<Request> parse(std::string_view data){
    if(data.empty() || data.size()>16U*1024U*1024U)return std::nullopt;
    Document document;
    document.doc=xmlReadMemory(data.data(),static_cast<int>(data.size()),nullptr,nullptr,XML_PARSE_NONET|XML_PARSE_NOERROR|XML_PARSE_NOWARNING);
    if(!document.doc || document.doc->intSubset)return std::nullopt;
    auto* root=xmlDocGetRootElement(document.doc);
    if(!is(root,psf,"PrintTicket") || attribute(root,"version")!="1")return std::nullopt;
    Request request;
    for(auto* node=root->children;node;node=node->next){
        if(node->type!=XML_ELEMENT_NODE)continue;
        if(!node->ns)return std::nullopt;
        const bool feature=is(node,psf,"Feature"),parameter=is(node,psf,"ParameterInit");
        if(!feature && !parameter)continue; // psf:Property 等不影響裝置設定
        const auto name=qname(document.doc,node,attribute(node,"name"));if(!name)return std::nullopt;
        if(parameter){
            if(keyword(name,"JobCopiesAllDocuments")){auto* value=first_value(node);if(!value)return std::nullopt;const auto n=integer(value);if(!n)return std::nullopt;request.copies=*n;}
            continue;
        }
        xmlNode* option=nullptr;for(auto* c=node->children;c;c=c->next)if(is(c,psf,"Option")){option=c;break;}
        if(!option)continue;
        const auto option_text=attribute(option,"name");
        std::optional<std::pair<std::string,std::string>> option_name;
        if(!option_text.empty()){option_name=qname(document.doc,option,option_text);if(!option_name)return std::nullopt;}
        const auto chosen=[&]()->std::optional<std::string>{return option_name && option_name->first==psk?std::optional{option_name->second}:std::optional<std::string>{std::string{}};};
        if(keyword(name,"PageMediaSize")){
            request.media=true;
            if(option_name){request.media_ns=option_name->first;request.media_name=option_name->second;}
            for(auto* c=option->children;c;c=c->next){
                if(!is(c,psf,"ScoredProperty"))continue;
                const auto property=qname(document.doc,c,attribute(c,"name"));if(!property)return std::nullopt;
                // 只有寬高屬性需要整數值；Option 可以帶私有或延伸的 ScoredProperty（任何值型別），一律略過。
                const bool width=keyword(property,"MediaSizeWidth"),height=keyword(property,"MediaSizeHeight");if(!width && !height)continue;
                auto* value=first_value(c);if(!value)continue; // psf:ParameterRef 形式的自訂尺寸不在支援範圍
                const auto n=integer(value);if(!n)return std::nullopt;
                if(*n<=0 || *n>INT32_MAX)return std::nullopt;
                (width?request.media_width:request.media_height)=static_cast<unsigned>(*n);
            }
        }
        else if(keyword(name,"PageOrientation"))request.orientation=chosen();
        else if(keyword(name,"PageOutputColor"))request.color=chosen();
        else if(keyword(name,"DocumentCollate"))request.collate=chosen();
    }
    return request;
}
// 把要求套到設定上；需要改成支援的選項時 conflict 設為 true。
void apply(const Request& r,PrinterSettings& s,const std::vector<PrinterSettings>& forms,bool& conflict){
    if(r.media){
        const PrinterSettings* chosen=nullptr;
        std::optional<unsigned> width=r.media_width,height=r.media_height;
        if(r.media_name && r.media_ns==psk){
            for(const auto& k:media)if(r.media_name==k.name){
                for(const auto& f:forms)if(f.paper==k.paper){chosen=&f;break;}
                if(!width)width=k.width;if(!height)height=k.height;break;}
        }else if(r.media_name && r.media_ns==forms_ns && r.media_name->starts_with("Form")){
            unsigned paper{};const auto& text=*r.media_name;const auto [at,error]=std::from_chars(text.data()+4,text.data()+text.size(),paper);
            if(error==std::errc{} && at==text.data()+text.size())for(const auto& f:forms)if(f.paper==paper){chosen=&f;break;}
        }
        if(!chosen && width && height)
            for(const auto& f:forms)if((f.paper_width>*width?f.paper_width-*width:*width-f.paper_width)<=500 && (f.paper_height>*height?f.paper_height-*height:*height-f.paper_height)<=500){chosen=&f;break;}
        if(chosen){s.paper=chosen->paper;s.form=chosen->form;s.paper_width=chosen->paper_width;s.paper_height=chosen->paper_height;}
        else if(width && height && *width<=3276700 && *height<=3276700){
            // 沒有對應表單：與 DEVMODE 的 dmPaperWidth／dmPaperLength 相同以自訂尺寸表示（0.1 mm 精度）。
            // 四捨五入後的寬高至少要各有 1 個裝置像素（與 printer_forms::printable 相同），否則產生的 DEVMODE 無法再用於 CreateDC。
            const unsigned w=(*width+50)/100*100,h=(*height+50)/100*100;
            const auto pw=printer_forms::pixels(w),ph=printer_forms::pixels(h);
            if(pw && ph && std::uint64_t{pw}*ph<=32U*1024U*1024U){
                if(w!=*width || h!=*height)conflict=true;
                s.paper=0;s.form.clear();s.paper_width=w;s.paper_height=h;
            }else conflict=true;
        }else conflict=true;
    }
    if(r.orientation){
        if(*r.orientation=="Portrait")s.landscape=false;else if(*r.orientation=="Landscape")s.landscape=true;
        else if(*r.orientation=="ReversePortrait"){s.landscape=false;conflict=true;}else if(*r.orientation=="ReverseLandscape"){s.landscape=true;conflict=true;}
        else conflict=true;
    }
    if(r.color){if(*r.color=="Color")s.monochrome=false;else if(*r.color=="Monochrome")s.monochrome=true;else if(*r.color=="Grayscale"){s.monochrome=true;conflict=true;}else conflict=true;}
    if(r.collate){if(*r.collate=="Collated")s.collate=true;else if(*r.collate=="Uncollated")s.collate=false;else conflict=true;}
    if(r.copies){if(*r.copies<1){s.copies=1;conflict=true;}else if(*r.copies>99){s.copies=99;conflict=true;}else s.copies=static_cast<unsigned>(*r.copies);}
    s.width=printer_forms::pixels(s.paper_width);s.height=printer_forms::pixels(s.paper_height);if(s.landscape)std::swap(s.width,s.height);
}
// XML 1.0 不允許 tab／LF／CR 以外的 C0 控制字元與 U+FFFE／U+FFFF，這類字元略過，輸出才是格式正確的 XML。
std::string escape(std::string_view text){
    std::string out;out.reserve(text.size());
    for(std::size_t i=0;i<text.size();++i){
        const char c=text[i];const auto u=static_cast<unsigned char>(c);if(u<0x20 && u!='\t' && u!='\n' && u!='\r')continue;
        if(u==0xef && i+2<text.size() && static_cast<unsigned char>(text[i+1])==0xbf && (static_cast<unsigned char>(text[i+2])&0xfe)==0xbe){i+=2;continue;}
        switch(c){case '&':out+="&amp;";break;case '<':out+="&lt;";break;case '>':out+="&gt;";break;case '"':out+="&quot;";break;default:out+=c;}}
    return out;
}
std::string header(const char* root){
    return std::string("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<psf:")+root+" xmlns:psf=\""+psf+"\" xmlns:psk=\""+psk+
           "\" xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" xmlns:xsd=\"http://www.w3.org/2001/XMLSchema\" xmlns:ns0000=\""+forms_ns+"\" version=\"1\">\n";
}
std::string value(const char* type,std::string_view text){return std::string("<psf:Value xsi:type=\"xsd:")+type+"\">"+std::string(text)+"</psf:Value>";}
std::string scored(const char* name,std::uint64_t number){return std::string("<psf:ScoredProperty name=\"psk:")+name+"\">"+value("integer",std::to_string(number))+"</psf:ScoredProperty>";}
std::string property(const char* name,const char* type,std::string_view text){return std::string("<psf:Property name=\"")+name+"\">"+value(type,text)+"</psf:Property>";}
std::string media_option(const PrinterSettings& s,bool display){
    std::string name;
    for(const auto& k:media)if(k.paper==s.paper && s.paper){name=std::string("psk:")+k.name;break;}
    if(name.empty() && s.paper)name="ns0000:Form"+std::to_string(s.paper);
    std::string out=name.empty()?"<psf:Option>":"<psf:Option name=\""+name+"\">";
    out+=scored("MediaSizeWidth",s.paper_width)+scored("MediaSizeHeight",s.paper_height);
    // 表單名稱來自 AddForm（只檢查長度），可能含孤立代理；以替代字元轉換，不讓例外中止續行。
    if(display && !s.form.empty())out+=property("psk:DisplayName","string",escape(utf16_to_utf8_lossy(s.form)));
    return out+"</psf:Option>";
}
std::string feature(const char* name,std::string_view body){return std::string("<psf:Feature name=\"psk:")+name+"\">"+std::string(body)+"</psf:Feature>\n";}
std::string option(const char* name){return std::string("<psf:Option name=\"psk:")+name+"\"/>";}
// 依範圍輸出：頁面範圍只有頁面功能；文件範圍加上 DocumentCollate；工作範圍再加上 JobCopiesAllDocuments。
std::string ticket(const PrinterSettings& s,unsigned scope){
    std::string out=header("PrintTicket");
    out+=feature("PageMediaSize",media_option(s,false));
    out+=feature("PageOrientation",option(s.landscape?"Landscape":"Portrait"));
    out+=feature("PageOutputColor",option(s.monochrome?"Monochrome":"Color"));
    out+=feature("PageResolution",std::string("<psf:Option>")+scored("ResolutionX",96)+scored("ResolutionY",96)+"</psf:Option>");
    if(scope>=1)out+=feature("DocumentCollate",option(s.collate?"Collated":"Uncollated"));
    if(scope>=2)out+="<psf:ParameterInit name=\"psk:JobCopiesAllDocuments\">"+value("integer",std::to_string(s.copies))+"</psf:ParameterInit>\n";
    return out+"</psf:PrintTicket>\n";
}
std::string capabilities(const PrinterSettings& s,const std::vector<PrinterSettings>& forms){
    const std::string pick=property("psf:SelectionType","QName","psk:PickOne");
    std::string out=header("PrintCapabilities");
    std::string sizes=pick;for(const auto& f:forms)sizes+=media_option(f,true);
    if(!s.paper)sizes+=media_option(s,false); // 目前的自訂尺寸
    out+=feature("PageMediaSize",sizes);
    out+=feature("PageOrientation",pick+option("Portrait")+option("Landscape"));
    out+=feature("PageOutputColor",pick+option("Color")+option("Monochrome"));
    out+=feature("PageResolution",pick+"<psf:Option>"+scored("ResolutionX",96)+scored("ResolutionY",96)+"</psf:Option>");
    out+=feature("DocumentCollate",pick+option("Collated")+option("Uncollated"));
    out+="<psf:ParameterDef name=\"psk:JobCopiesAllDocuments\">"+property("psf:DataType","QName","xsd:integer")+property("psf:DefaultValue","integer","1")+
         property("psf:MinValue","integer","1")+property("psf:MaxValue","integer","99")+property("psf:Multiple","integer","1")+
         property("psf:Mandatory","QName","psk:Unconditional")+property("psf:UnitType","string","copies")+"</psf:ParameterDef>\n";
    // 可列印區域就是整張紙（沒有硬體邊界），依目前方向。
    const auto w=s.landscape?s.paper_height:s.paper_width,h=s.landscape?s.paper_width:s.paper_height;
    out+="<psf:Property name=\"psk:PageImageableSize\"><psf:Property name=\"psk:ImageableSizeWidth\">"+value("integer",std::to_string(w))+
         "</psf:Property><psf:Property name=\"psk:ImageableSizeHeight\">"+value("integer",std::to_string(h))+"</psf:Property>"+
         "<psf:Property name=\"psk:ImageableArea\"><psf:Property name=\"psk:OriginWidth\">"+value("integer","0")+"</psf:Property>"+
         "<psf:Property name=\"psk:OriginHeight\">"+value("integer","0")+"</psf:Property><psf:Property name=\"psk:ExtentWidth\">"+value("integer",std::to_string(w))+
         "</psf:Property><psf:Property name=\"psk:ExtentHeight\">"+value("integer",std::to_string(h))+"</psf:Property></psf:Property></psf:Property>\n";
    return out+"</psf:PrintCapabilities>\n";
}
}
std::optional<std::uint32_t> WindowsServices::invoke_print_ticket(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    using namespace print_ticket;
    if(!printing_)printing_=std::make_shared<PrintingState>();
    const WindowsCall arg(state,memory,service);auto name=service.symbol;
    if(name=="BindPTProviderThunk")name="PTOpenProviderEx";else if(name=="UnbindPTProviderThunk")name="PTCloseProvider";
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    const bool available=native_gui_ && runtime_.network.external_io;
    const auto printer=[&](std::uint64_t at){
        // 超過 512 個碼元仍沒有 NUL 的名稱不可能是已安裝的印表機（read_utf16 以 invalid_argument 回報），同樣回 ERROR_INVALID_PRINTER_NAME。
        if(!at)return false;std::u16string value;try{value=read_utf16(memory,GuestAddress{at},512);}catch(const std::invalid_argument&){return false;}
        for(auto& c:value)if(c>=u'A' && c<=u'Z')c+=32;return available && value==u"win64 pdf";};
    try{
        if(name=="PTQuerySchemaVersionSupport"){
            if(!arg(0) || !arg(1))return finish(e_invalidarg);memory.check(GuestAddress{arg(1)},4,Access::Write);
            if(!printer(arg(0)))return finish(invalid_printer);
            memory.store(GuestAddress{arg(1)},32,1);return finish(0);
        }
        if(name=="PTOpenProvider" || name=="PTOpenProviderEx"){
            // 只支援 Print Schema 第 1 版：PTOpenProvider 要求的版本必須是 1；Ex 版在 dwMaxVersion 以內取第 1 版。
            const bool ex=name=="PTOpenProviderEx";const auto out=arg(ex?3:2),used=ex?arg(4):0;
            if(!arg(0) || !out || (ex && !used))return finish(e_invalidarg);
            memory.check(GuestAddress{out},unit,Access::Write);if(used)memory.check(GuestAddress{used},4,Access::Write);
            memory.store(GuestAddress{out},bits,0);
            const auto version=static_cast<std::uint32_t>(arg(1));if(ex?version<1:version!=1)return finish(e_invalidarg);
            if(!printer(arg(0)))return finish(invalid_printer);
            if(printing_->ticket_providers.size()>=1024)return finish(e_outofmemory);
            const auto handle=allocate_heap(memory,unit);if(!handle)return finish(e_outofmemory);
            printing_->ticket_providers.emplace(handle,threads_.current);
            memory.store(GuestAddress{out},bits,handle);if(used)memory.store(GuestAddress{used},32,1);return finish(0);
        }
        if(name=="PTCloseProvider"){
            if(!printing_->ticket_providers.erase(arg(0)))return finish(e_handle);
            (void)free_heap(memory,arg(0),state);return finish(0);
        }
        if(name=="PTReleaseMemory"){
            if(!arg(0))return finish(0);
            if(!printing_->ticket_buffers.erase(arg(0)))return finish(e_invalidarg);
            (void)free_heap(memory,arg(0),state);return finish(0);
        }
    }catch(const MemoryFault&){return finish(e_invalidarg);}
    // 其餘函式讀寫客體 IStream：以服務續行呼叫串流方法。
    return nested_continuation(state,memory,"Print Ticket",[this,service,name](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
        const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
        std::vector<std::uint64_t> blocks;
        struct Release {WindowsServices& self;GuestMemory& m;GuestState& s;std::vector<std::uint64_t>& blocks;~Release(){for(const auto block:blocks)(void)self.free_heap(m,block,s);}} release{*this,m,s,blocks};
        const auto scratch=[&](std::size_t size)->std::uint64_t{const auto block=allocate_heap(m,std::max<std::size_t>(size,1));if(!block)throw std::bad_alloc{};blocks.push_back(block);return block;};
        const auto method=[&](std::uint64_t object,unsigned slot){
            if(!object)throw MemoryFault(GuestAddress{object},Access::Read,unit,"IStream 為空");
            return m.load(GuestAddress{m.load(GuestAddress{object},bits)+slot*unit},bits);};
        const auto provider_valid=[&]{return printing_ && printing_->ticket_providers.contains(call(0));};
        // 從串流目前位置讀到結尾（ISequentialStream::Read 回 S_FALSE 或 0 位元組）；失敗傳回 HRESULT。
        const auto read=[&](std::uint64_t stream,std::string& out)->service_callback::Task<std::uint32_t>{
            const auto buffer=scratch(65536+4),got=buffer+65536;
            for(;;){
                m.store(GuestAddress{got},32,0);
                const auto hr=static_cast<std::uint32_t>(co_await service_callback::call_value(method(stream,3),{stream,buffer,65536,got}));
                if(hr&0x80000000U)co_return hr;
                const auto n=std::min<std::uint64_t>(m.load(GuestAddress{got},32),65536);
                if(out.size()+n>16U*1024U*1024U)co_return e_outofmemory;
                std::vector<std::uint8_t> bytes(static_cast<std::size_t>(n));if(n)m.read(GuestAddress{buffer},bytes);out.append(bytes.begin(),bytes.end());
                if(!n || hr==1)co_return 0;
            }
        };
        const auto write=[&](std::uint64_t stream,const std::string& text)->service_callback::Task<std::uint32_t>{
            const auto buffer=scratch(65536+4),done=buffer+65536;std::size_t at=0;
            while(at<text.size()){
                const auto n=std::min<std::size_t>(65536,text.size()-at);
                m.write(GuestAddress{buffer},std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(text.data()+at),n));m.store(GuestAddress{done},32,0);
                const auto hr=static_cast<std::uint32_t>(co_await service_callback::call_value(method(stream,4),{stream,buffer,n,done}));
                if(hr&0x80000000U)co_return hr;
                if(m.load(GuestAddress{done},32)!=n)co_return medium_full;
                at+=n;
            }
            co_return 0;
        };
        // 錯誤訊息 BSTR（選用輸出）。
        const auto message=[&](std::uint64_t out,std::u16string_view text)->service_callback::Task<std::uint32_t>{
            if(!out)co_return 0;const auto bytes=utf16_bytes(text);const auto block=scratch(bytes.size());m.write(GuestAddress{block},bytes);
            const auto bstr=co_await service_callback::call_value(resolve("oleaut32.dll","SysAllocString").value,{block});
            m.store(GuestAddress{out},bits,bstr);co_return 0;
        };
        const auto base_settings=[&]{return printing_->defaults?*printing_->defaults:PrinterSettings{};};
        try{
            unsigned form_error=0;
            const auto forms=[&]{auto list=available_printer_settings(form_error);if(form_error)throw std::bad_alloc{};return list;};
            if(name=="PTConvertDevModeToPrintTicket"){
                const std::uint64_t size=static_cast<std::uint32_t>(call(1)),devmode=call(2),scope=static_cast<std::uint32_t>(call(3)),stream=call(4);
                if(!provider_valid())co_return finish(e_handle);
                if(!devmode || !stream || scope>2 || size<72)co_return finish(e_invalidarg);
                const auto declared=std::uint64_t{static_cast<std::uint32_t>(m.load(GuestAddress{devmode+68},16))}+m.load(GuestAddress{devmode+70},16);
                if(declared>size)co_return finish(e_invalidarg);
                auto settings=base_settings();if(read_printer_settings(m,devmode,true,settings))co_return finish(e_invalidarg);
                co_return finish(co_await write(stream,ticket(settings,static_cast<unsigned>(scope))));
            }
            if(name=="PTConvertPrintTicketToDevMode"){
                const std::uint64_t stream=call(1),base=static_cast<std::uint32_t>(call(2)),scope=static_cast<std::uint32_t>(call(3)),size_out=call(4),devmode_out=call(5),error_out=call(6);
                if(error_out)m.store(GuestAddress{error_out},bits,0);
                if(!provider_valid())co_return finish(e_handle);
                if(!stream || !size_out || !devmode_out || base>1 || scope>2)co_return finish(e_invalidarg);
                m.store(GuestAddress{size_out},32,0);m.store(GuestAddress{devmode_out},bits,0);
                std::string data;if(const auto hr=co_await read(stream,data))co_return finish(hr);
                const auto request=parse(data);
                if(!request){co_await message(error_out,u"PrintTicket 不是有效的 Print Schema 文件");co_return finish(ticket_format);}
                if(!provider_valid())co_return finish(e_handle);
                auto settings=base_settings();bool conflict=false;apply(*request,settings,forms(),conflict);
                const auto bytes=printer_devmode(true,settings);
                if(printing_->ticket_buffers.size()>=4096)co_return finish(e_outofmemory);
                const auto block=allocate_heap(m,bytes.size());if(!block)co_return finish(e_outofmemory);
                m.write(GuestAddress{block},bytes);printing_->ticket_buffers.insert(block);
                m.store(GuestAddress{size_out},32,bytes.size());m.store(GuestAddress{devmode_out},bits,block);co_return finish(0);
            }
            if(name=="PTMergeAndValidatePrintTicket"){
                const std::uint64_t base=call(1),delta=call(2),scope=static_cast<std::uint32_t>(call(3)),result=call(4),error_out=call(5);
                if(error_out)m.store(GuestAddress{error_out},bits,0);
                if(!provider_valid())co_return finish(e_handle);
                if(!base || !result || scope>2)co_return finish(e_invalidarg);
                std::string data;if(const auto hr=co_await read(base,data))co_return finish(hr);
                const auto base_request=parse(data);
                if(!base_request){co_await message(error_out,u"基礎 PrintTicket 不是有效的 Print Schema 文件");co_return finish(ticket_format);}
                std::optional<Request> delta_request;
                if(delta){
                    std::string more;if(const auto hr=co_await read(delta,more))co_return finish(hr);
                    delta_request=parse(more);
                    if(!delta_request){co_await message(error_out,u"差異 PrintTicket 不是有效的 Print Schema 文件");co_return finish(delta_format);}
                }
                if(!provider_valid())co_return finish(e_handle);
                const auto list=forms();auto settings=base_settings();bool conflict=false;
                apply(*base_request,settings,list,conflict);if(delta_request)apply(*delta_request,settings,list,conflict);
                if(const auto hr=co_await write(result,ticket(settings,static_cast<unsigned>(scope))))co_return finish(hr);
                co_return finish(conflict?conflict_resolved:no_conflict);
            }
            if(name=="PTGetPrintCapabilities"){
                const auto source=call(1),stream=call(2),error_out=call(3);
                if(error_out)m.store(GuestAddress{error_out},bits,0);
                if(!provider_valid())co_return finish(e_handle);
                if(!stream)co_return finish(e_invalidarg);
                auto settings=base_settings();
                if(source){
                    std::string data;if(const auto hr=co_await read(source,data))co_return finish(hr);
                    const auto request=parse(data);
                    if(!request){co_await message(error_out,u"PrintTicket 不是有效的 Print Schema 文件");co_return finish(ticket_format);}
                    bool conflict=false;apply(*request,settings,forms(),conflict);
                }
                if(!provider_valid())co_return finish(e_handle);
                co_return finish(co_await write(stream,capabilities(settings,forms())));
            }
            co_return finish(e_fail);
        }catch(const MemoryFault&){co_return finish(e_invalidarg);}catch(const std::bad_alloc&){co_return finish(e_outofmemory);}
    });
}
