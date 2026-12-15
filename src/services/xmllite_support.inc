// xmllite（xmllite.h）的命名空間層級支援：服務描述、物件狀態、以 libxml2 SAX2 事件預先解析的節點序列與編碼轉換。
// 由 windows_msxml.cpp 的匿名命名空間引入；方法實作在 xmllite_methods.inc（invoke_msxml 開頭）。
namespace xmllite {
// IXmlReader（IUnknown 之後 20 個方法）、IXmlWriter（28 個）、IXmlReaderInput／IXmlWriterOutput（只有 IUnknown）的 COM 槽位，順序依公開 IDL。
inline constexpr WindowsServiceDescriptor reader_methods[]{
    {"internal-xmllite","QueryInterface",3},{"internal-xmllite","AddRef",1},{"internal-xmllite","Release",1},
    {"internal-xmllite","SetInput",2},{"internal-xmllite","GetProperty",3,0,0,2},{"internal-xmllite","SetProperty",3,0,0,2},
    {"internal-xmllite","Read",2},{"internal-xmllite","GetNodeType",2},{"internal-xmllite","MoveToFirstAttribute",1},
    {"internal-xmllite","MoveToNextAttribute",1},{"internal-xmllite","MoveToAttributeByName",3},{"internal-xmllite","MoveToElement",1},
    {"internal-xmllite","GetQualifiedName",3},{"internal-xmllite","GetNamespaceUri",3},{"internal-xmllite","GetLocalName",3},
    {"internal-xmllite","GetPrefix",3},{"internal-xmllite","GetValue",3},{"internal-xmllite","ReadValueChunk",4,0,0,4},
    {"internal-xmllite","GetBaseUri",3},{"internal-xmllite","IsDefault",1},{"internal-xmllite","IsEmptyElement",1},
    {"internal-xmllite","GetLineNumber",2},{"internal-xmllite","GetLinePosition",2},{"internal-xmllite","GetAttributeCount",2},
    {"internal-xmllite","GetDepth",2},{"internal-xmllite","IsEOF",1}};
inline constexpr WindowsServiceDescriptor writer_methods[]{
    {"internal-xmllite","QueryInterface",3},{"internal-xmllite","AddRef",1},{"internal-xmllite","Release",1},
    {"internal-xmllite","SetOutput",2},{"internal-xmllite","GetProperty",3,0,0,2},{"internal-xmllite","SetProperty",3,0,0,2},
    {"internal-xmllite","WriteAttributes",3,0,0,4},{"internal-xmllite","WriteAttributeString",5},{"internal-xmllite","WriteCData",2},
    {"internal-xmllite","WriteCharEntity",2,0,0,2},{"internal-xmllite","WriteChars",3,0,0,4},{"internal-xmllite","WriteComment",2},
    {"internal-xmllite","WriteDocType",5},{"internal-xmllite","WriteElementString",5},{"internal-xmllite","WriteEndDocument",1},
    {"internal-xmllite","WriteEndElement",1},{"internal-xmllite","WriteEntityRef",2},{"internal-xmllite","WriteFullEndElement",1},
    {"internal-xmllite","WriteName",2},{"internal-xmllite","WriteNmToken",2},{"internal-xmllite","WriteNode",3,0,0,4},
    {"internal-xmllite","WriteNodeShallow",3,0,0,4},{"internal-xmllite","WriteProcessingInstruction",3},{"internal-xmllite","WriteQualifiedName",3},
    {"internal-xmllite","WriteRaw",2},{"internal-xmllite","WriteRawChars",3,0,0,4},{"internal-xmllite","WriteStartDocument",2,0,0,2},
    {"internal-xmllite","WriteStartElement",4},{"internal-xmllite","WriteString",2},{"internal-xmllite","WriteSurrogateCharEntity",3,0,0,6},
    {"internal-xmllite","WriteWhitespace",2},{"internal-xmllite","Flush",1}};
inline constexpr WindowsServiceDescriptor unknown_methods[]{
    {"internal-xmllite","QueryInterface",3},{"internal-xmllite","AddRef",1},{"internal-xmllite","Release",1}};
inline constexpr WindowsServiceDescriptor exports[]{
    {"xmllite.dll","CreateXmlReader",3},{"xmllite.dll","CreateXmlReaderInputWithEncodingCodePage",6,0,0,0xc},
    {"xmllite.dll","CreateXmlReaderInputWithEncodingName",6,0,0,0x8},{"xmllite.dll","CreateXmlWriter",3},
    {"xmllite.dll","CreateXmlWriterOutputWithEncodingCodePage",4,0,0,0x4},{"xmllite.dll","CreateXmlWriterOutputWithEncodingName",4}};
// HRESULT（xmllite.h 的 XmlError 與一般 COM 錯誤）。
inline constexpr std::uint32_t s_false=1,e_invalidarg=0x80070057U,e_pointer=0x80004003U,e_nointerface=0x80004002U,e_unexpected=0x8000ffffU,
    e_outofmemory=0x8007000eU,e_pending=0x8000000aU,mx_e_inputend=0xc00cee01U,mx_e_encoding=0xc00cee02U,wc_e_xmlcharacter=0xc00cee2bU,
    wc_e_syntax=0xc00cee2dU,wc_e_name=0xc00cee39U,wc_e_rootelement=0xc00cee3aU,wc_e_elementmatch=0xc00cee3bU,wc_e_dtdprohibited=0xc00cee4fU,
    nc_e_undeclaredprefix=0xc00cee65U,sc_e_maxelementdepth=0xc00cee81U,wr_e_nonwhitespace=0xc00cef01U,wr_e_duplicateattribute=0xc00cef04U,
    wr_e_namespaceundeclared=0xc00cef09U,wr_e_invalidaction=0xc00cef0bU,wr_e_invalidsurrogatepair=0xc00cef0cU,wc_e_namecharacter=0xc00cee2cU,
    wr_e_nsprefixdeclared=0xc00cef02U,wr_e_nsprefixwithemptynsuri=0xc00cef03U,wr_e_xmlnsprefixdeclaration=0xc00cef05U,
    wr_e_xmlprefixdeclaration=0xc00cef06U,wr_e_xmlnsurideclaration=0xc00cef08U,wr_e_xmlurideclaration=0xc00cef07U,wr_e_invalidxmlspace=0xc00cef0aU,
    wc_e_publicid=0xc00cee42U,wc_e_systemid=0xc00cee4bU,wc_e_uniqueattribute=0xc00cee3cU,wc_e_undeclaredentity=0xc00cee47U,wc_e_norecursion=0xc00cee45U,
    sc_e_maxentityexpansion=0xc00cee82U,nc_e_qnamecharacter=0xc00cee61U,nc_e_namecolon=0xc00cee63U,nc_e_emptyuri=0xc00cee66U,
    nc_e_xmlprefixreserved=0xc00cee67U,nc_e_xmlnsprefixreserved=0xc00cee68U,nc_e_xmlurireserved=0xc00cee69U,nc_e_xmlnsurireserved=0xc00cee6aU;
inline constexpr std::u16string_view xml_uri=u"http://www.w3.org/XML/1998/namespace",xmlns_uri=u"http://www.w3.org/2000/xmlns/";
enum class Kind{Reader,Writer,Input,Output};
struct Attribute{std::u16string prefix,local,uri,value;bool is_default{};std::uint32_t line{},column{};};
struct Node{std::uint32_t type{},depth{},line{},column{};std::u16string prefix,local,uri,value;bool empty{};std::vector<Attribute> attributes;};
// bindings：本起始標籤宣告的前置字；used：本起始標籤實際使用的前置字與其 URI（同一標籤內不得再改綁）。
struct Element{std::u16string name;std::vector<std::pair<std::u16string,std::u16string>> bindings,used;bool element_children{},has_text{};};
struct Object{
    Kind kind{};std::uint32_t references{1};
    // Input／Output：建立時已 AddRef 的客體串流與編碼（空字串表示自動偵測；bad_encoding 表示碼頁或名稱 ICU 無法開啟）。
    std::uint64_t stream{};std::string encoding;bool hint{},bad_encoding{};std::u16string base_uri;
    // Reader：SetInput 時讀入的原始位元組（第一次 Read 才解析）、解析後的節點序列與目前位置；屬性值依 xmllite.h 的 XmlReaderProperty。
    std::vector<std::uint8_t> raw;std::uint32_t read_error{};std::string input_encoding;bool input_hint{};std::u16string input_base;
    bool loaded{};std::vector<Node> nodes;std::size_t index{SIZE_MAX};int attribute{-1};std::size_t chunk{};std::uint32_t error{},state{4};
    std::uint64_t multi_language{},resolver{};std::uint32_t dtd{},conformance{2},max_depth{256},max_expansion{100000};bool random_access{};
    // 交給客體的字串（GetLocalName 等）：在下一次 Read／SetInput／Release 前保持有效。
    std::vector<std::pair<std::u16string,std::uint64_t>> cache;
    // Writer：輸出串流（已 QI 為 ISequentialStream 並持有參照）、待寫入文字與元素堆疊；屬性值依 XmlWriterProperty。
    // attributes／expanded：目前起始標籤已寫出的屬性限定名稱與（命名空間 URI，區域名稱），用來拒絕重複屬性。
    std::uint64_t sink{};std::string output_encoding{"UTF-8"};std::u16string pending;std::vector<Element> elements;std::vector<std::u16string> attributes;
    std::vector<std::pair<std::u16string,std::u16string>> expanded;
    bool indent{},bom{true},omit{},tag_open{},wrote_any{},wrote_bom{},doctype{},root_closed{},closed{},declaration{},compact{true};
    std::uint32_t writer_conformance{2},generated_prefix{};
};
struct State{std::mutex guard;std::map<std::uint64_t,Object> objects;std::map<Kind,std::uint64_t> vtables;};
// 每個 WindowsServices 一份狀態（vtable 與物件位址只在該客體記憶體有效）；WindowsServices 解構時以 forget 移除，同址的新實例會重新建立。
struct Registry{std::mutex guard;std::map<const void*,std::unique_ptr<State>> states;};
inline Registry& registry(){static Registry value;return value;}
inline State& state_of(const void* owner){
    auto& r=registry();const std::lock_guard lock(r.guard);auto& slot=r.states[owner];if(!slot)slot=std::make_unique<State>();return *slot;
}
inline void forget(const void* owner){
    std::unique_ptr<State> old;auto& r=registry();
    {const std::lock_guard lock(r.guard);if(const auto it=r.states.find(owner);it!=r.states.end()){old=std::move(it->second);r.states.erase(it);}}
}
inline std::u16string from_xml(const xmlChar* text){return text?utf8_to_utf16_lossy(reinterpret_cast<const char*>(text)):std::u16string{};}
// ICU 轉換：碼頁以 mlang 表找出 ICU 轉換器名稱；名稱直接交給 ICU（含 IANA 別名）。
inline std::string icu_name(std::uint32_t codepage,const std::string& name){
    if(!name.empty()){
        // 未標明位元組順序的 UTF-16（含 Windows 慣用的 "unicode"）在 Windows 上是小端序；不交給 ICU 的 "UTF-16"（大端序並自行加 BOM）。
        std::string lower(name);for(auto& c:lower)c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if(lower=="utf-16" || lower=="unicode" || lower=="utf-16le" || lower=="ucs-2")return "UTF-16LE";
        if(lower=="utf-16be" || lower=="unicodefffe")return "UTF-16BE";if(lower=="utf-8" || lower=="utf8")return "UTF-8";
        // 其他別名先交給 ICU 找出實際轉換器：未標明位元組順序的 UTF-16／UTF-32（ISO-10646-UCS-2、UCS-4 等）在 ICU 會自行插入 BOM，
        // 改用 Windows 慣用的小端序固定轉換器，BOM 只由寫入器依 ByteOrderMark 於開頭寫出一次。
        UErrorCode error=U_ZERO_ERROR;mlang::Converter codec(ucnv_open(name.c_str(),&error));
        if(U_SUCCESS(error) && codec){
            error=U_ZERO_ERROR;const char* actual=ucnv_getName(codec.get(),&error);
            // Unicode 家族一律回傳固定拼法：寫入器依名稱決定 BOM 與宣告，不因呼叫端的大小寫或別名（utf-32le、UnicodeLittle）而不同。
            // ICU 的帶選項名稱（UnicodeLittle、UnicodeBig、x-UTF-16LE-BOM＝"UTF-16LE,version=1" 等，每次轉換都自行寫 BOM）先去掉選項。
            if(U_SUCCESS(error) && actual){std::string_view canonical(actual);canonical=canonical.substr(0,canonical.find(','));
                if(canonical=="UTF-16" || canonical=="UTF-16LE")return "UTF-16LE";if(canonical=="UTF-16BE")return "UTF-16BE";
                if(canonical=="UTF-32" || canonical=="UTF-32LE")return "UTF-32LE";if(canonical=="UTF-32BE")return "UTF-32BE";if(canonical=="UTF-8")return "UTF-8";}
        }
        return name;
    }
    if(codepage==1200)return "UTF-16LE";if(codepage==1201)return "UTF-16BE";if(codepage==65001)return "UTF-8";
    if(const auto* page=mlang::find_page(codepage);page && mlang::available(page))return page->encoding;
    return {};
}
inline std::optional<std::u16string> decode(std::span<const std::uint8_t> bytes,const std::string& name){
    UErrorCode error=U_ZERO_ERROR;mlang::Converter codec(ucnv_open(name.c_str(),&error));if(U_FAILURE(error) || !codec)return std::nullopt;
    std::u16string out(bytes.size()*2+16,u'\0');error=U_ZERO_ERROR;
    const auto length=ucnv_toUChars(codec.get(),reinterpret_cast<UChar*>(out.data()),static_cast<int32_t>(out.size()),reinterpret_cast<const char*>(bytes.data()),static_cast<int32_t>(bytes.size()),&error);
    if(U_FAILURE(error))return std::nullopt;out.resize(static_cast<std::size_t>(length));return out;
}
// 寫入器的編碼：無法表示的字元輸出為 &#xHHHH;（與 xmllite 相同，不中斷寫入）。
inline bool valid_encoding(const std::string& name){
    if(name.empty())return false;if(name=="UTF-8")return true;
    UErrorCode error=U_ZERO_ERROR;mlang::Converter codec(ucnv_open(name.c_str(),&error));return U_SUCCESS(error) && codec!=nullptr;
}
// 文件本身指定編碼：BOM，或 ASCII 相容的 XML 宣告含 encoding。
inline bool declares_encoding(const std::vector<std::uint8_t>& bytes){
    if(bytes.size()>=2 && ((bytes[0]==0xff && bytes[1]==0xfe) || (bytes[0]==0xfe && bytes[1]==0xff)))return true;
    if(bytes.size()>=3 && bytes[0]==0xef && bytes[1]==0xbb && bytes[2]==0xbf)return true;
    const std::string_view head(reinterpret_cast<const char*>(bytes.data()),std::min<std::size_t>(bytes.size(),256));
    if(!head.starts_with("<?xml"))return false;
    const auto end=head.find("?>");return head.substr(0,end).find("encoding")!=std::string_view::npos;
}
inline std::optional<std::string> encode(std::u16string_view text,const std::string& name){
    if(name=="UTF-8")return utf16_to_utf8_lossy(text);
    UErrorCode error=U_ZERO_ERROR;mlang::Converter codec(ucnv_open(name.c_str(),&error));if(U_FAILURE(error) || !codec)return std::nullopt;
    error=U_ZERO_ERROR;ucnv_setFromUCallBack(codec.get(),UCNV_FROM_U_CALLBACK_ESCAPE,UCNV_ESCAPE_XML_HEX,nullptr,nullptr,&error);
    std::string out(text.size()*8+16,'\0');error=U_ZERO_ERROR;
    const auto length=ucnv_fromUChars(codec.get(),out.data(),static_cast<int32_t>(out.size()),reinterpret_cast<const UChar*>(text.data()),static_cast<int32_t>(text.size()),&error);
    if(U_FAILURE(error))return std::nullopt;out.resize(static_cast<std::size_t>(length));return out;
}
inline std::string iana_name(const std::string& icu){
    if(icu=="UTF-8")return "UTF-8";if(icu=="UTF-16LE" || icu=="UTF-16BE" || icu=="UTF-16")return "UTF-16";
    if(icu=="UTF-32LE" || icu=="UTF-32BE" || icu=="UTF-32")return "UTF-32";
    UErrorCode error=U_ZERO_ERROR;const char* standard=ucnv_getStandardName(icu.c_str(),"IANA",&error);
    return U_SUCCESS(error) && standard?standard:icu;
}
struct ParseOptions{std::string encoding;bool dtd{},fragment{};std::uint32_t max_depth{},max_expansion{};};
inline constexpr std::string_view fragment_open="<x64arm-fragment>",fragment_close="</x64arm-fragment>";
inline std::uint32_t map_error(int code,std::string_view message){
    switch(code){
    case XML_ERR_DOCUMENT_EMPTY:case XML_ERR_TAG_NOT_FINISHED:case XML_ERR_LTSLASH_REQUIRED:case XML_ERR_GT_REQUIRED:return mx_e_inputend;
    case XML_ERR_TAG_NAME_MISMATCH:return wc_e_elementmatch;case XML_ERR_DOCUMENT_END:return wc_e_rootelement;
    case XML_ERR_INVALID_CHAR:return wc_e_xmlcharacter;case XML_ERR_NAME_REQUIRED:return wc_e_name;
    case XML_ERR_ATTRIBUTE_REDEFINED:return wc_e_uniqueattribute;case XML_ERR_UNDECLARED_ENTITY:return wc_e_undeclaredentity;
    case XML_ERR_ENTITY_LOOP:return wc_e_norecursion;
    case XML_ERR_UNKNOWN_ENCODING:case XML_ERR_UNSUPPORTED_ENCODING:case XML_ERR_INVALID_ENCODING:return mx_e_encoding;
    case XML_ERR_INTERNAL_ERROR:return message.find("Excessive depth")!=message.npos?sc_e_maxelementdepth:wc_e_syntax; // 未設 XML_PARSE_HUGE 時的 256 層上限
    default:return wc_e_syntax;
    }
}
// 命名空間錯誤（libxml2 只記為 XML_ERR_ERROR、不中止解析，xmllite 一律回報）：依代碼與訊息對應 NC_E_*。
inline std::uint32_t map_namespace_error(int code,std::string_view message){
    switch(code){
    case XML_NS_ERR_UNDEFINED_NAMESPACE:return nc_e_undeclaredprefix;case XML_NS_ERR_QNAME:return nc_e_qnamecharacter;
    case XML_NS_ERR_ATTRIBUTE_REDEFINED:return wc_e_uniqueattribute;case XML_NS_ERR_EMPTY:return nc_e_emptyuri;case XML_NS_ERR_COLON:return nc_e_namecolon;
    case XML_NS_ERR_XML_NAMESPACE:
        if(message.find("Empty XML namespace")!=message.npos)return nc_e_emptyuri; // SAX2 路徑的 xmlns:p=""
        if(message.find("xmlns prefix")!=message.npos)return nc_e_xmlnsprefixreserved;
        if(message.find("xmlns namespace")!=message.npos)return nc_e_xmlnsurireserved;
        if(message.find("xml namespace prefix")!=message.npos)return nc_e_xmlprefixreserved;
        return nc_e_xmlurireserved;
    default:return wc_e_syntax;
    }
}
// XML 宣告（libxml2 的 SAX 不回報）：依原始位元組辨認 "<?xml"，逐一取出 version／encoding／standalone（保留來源順序）。
inline std::optional<Node> declaration(const std::u16string& head){
    std::size_t at=0;if(!head.empty() && head[0]==0xfeff)at=1;
    if(head.compare(at,5,u"<?xml")!=0 || at+5>=head.size() || !(head[at+5]==u' ' || head[at+5]==u'\t' || head[at+5]==u'\r' || head[at+5]==u'\n'))return std::nullopt;
    const auto end=head.find(u"?>",at);if(end==head.npos)return std::nullopt;
    Node node;node.type=17;node.local=u"xml";node.line=1;node.column=static_cast<std::uint32_t>(at+3);
    std::size_t p=at+5;
    while(p<end){
        while(p<end && (head[p]==u' ' || head[p]==u'\t' || head[p]==u'\r' || head[p]==u'\n'))++p;
        const auto name_start=p;while(p<end && head[p]!=u'=' && head[p]!=u' ')++p;
        if(p>=end)break;const auto name=head.substr(name_start,p-name_start);
        while(p<end && head[p]!=u'\'' && head[p]!=u'"')++p;if(p>=end)break;
        const auto quote=head[p++];const auto value_end=head.find(quote,p);if(value_end==head.npos || value_end>end)break;
        Attribute attribute;attribute.local=name;attribute.value=head.substr(p,value_end-p);attribute.line=1;attribute.column=static_cast<std::uint32_t>(name_start+1);
        node.attributes.push_back(std::move(attribute));p=value_end+1;
    }
    return node;
}
struct ParseResult{std::vector<Node> nodes;std::uint32_t error{};};
// SAX2 事件轉成 xmllite 節點序列：致命錯誤前已發出的節點全部保留，錯誤接在最後一個節點之後（與 xmllite 的拉式剖析相同，
// 截斷或後段格式錯誤的文件仍可讀出前面的內容）。text 累積相鄰的字元資料（含實體替換文字），遇到其他事件才成為一個節點。
struct Sax{
    const ParseOptions* options{};ParseResult* out{};xmlParserCtxtPtr ctxt{};
    std::string text;std::uint32_t text_line{},text_column{},depth{};std::vector<bool> empties;
    bool stopped{};int fatal{};std::string message;std::uint64_t expanded{};std::size_t removed{};
};
inline Sax& sax_of(void* user){return *static_cast<Sax*>(user);}
// 實體替換文字的事件：libxml2 展開期間把目前內容的 depth（實體巢狀深度）加一。
inline bool in_entity(const Sax& s){return s.ctxt->depth>0;}
inline std::uint32_t depth_of(const Sax& s,std::uint32_t depth){return s.options->fragment && depth?depth-1:depth;}
inline void stop(Sax& s,std::uint32_t code) noexcept{if(!s.out->error)s.out->error=code;if(!s.stopped){s.stopped=true;xmlStopParser(s.ctxt);}}
inline void position(Sax& s,std::uint32_t& line,std::uint32_t& column){
    line=static_cast<std::uint32_t>(std::max(0,xmlSAX2GetLineNumber(s.ctxt)));auto value=static_cast<std::int64_t>(std::max(0,xmlSAX2GetColumnNumber(s.ctxt)));
    // 片段：第一行扣掉合成起始標籤、加回自文字移除的宣告長度。
    if(s.options->fragment && line==1)value=std::max<std::int64_t>(1,value-static_cast<std::int64_t>(fragment_open.size())+static_cast<std::int64_t>(s.removed));
    column=static_cast<std::uint32_t>(value);
}
inline void flush(Sax& s){
    if(s.text.empty())return;
    Node node;node.depth=depth_of(s,s.depth);node.line=s.text_line;node.column=s.text_column;
    node.type=std::all_of(s.text.begin(),s.text.end(),[](char c){return c==' ' || c=='\t' || c=='\r' || c=='\n';})?13U:3U;
    node.value=utf8_to_utf16_lossy(s.text);s.text.clear();s.out->nodes.push_back(std::move(node));
}
inline void sax_characters(void* user,const xmlChar* data,int length){
    auto& s=sax_of(user);if(s.stopped || length<=0)return;
    try{
        if(in_entity(s) && s.options->max_expansion){
            s.expanded+=static_cast<std::uint64_t>(length);if(s.expanded>s.options->max_expansion){stop(s,sc_e_maxentityexpansion);return;}
        }
        if(s.text.empty())position(s,s.text_line,s.text_column);
        s.text.append(reinterpret_cast<const char*>(data),static_cast<std::size_t>(length));
    }catch(...){stop(s,e_outofmemory);}
}
// 每個 CDATA 區段是獨立節點（逐段解析時 libxml2 一次交出整段）。
inline void sax_cdata(void* user,const xmlChar* data,int length){
    auto& s=sax_of(user);if(s.stopped || length<0)return;
    try{
        flush(s);Node node;node.type=4;node.depth=depth_of(s,s.depth);position(s,node.line,node.column);
        node.value=utf8_to_utf16_lossy(std::string_view(reinterpret_cast<const char*>(data),static_cast<std::size_t>(length)));s.out->nodes.push_back(std::move(node));
    }catch(...){stop(s,e_outofmemory);}
}
inline void push_simple(Sax& s,std::uint32_t type,const xmlChar* local,const xmlChar* value){
    flush(s);Node node;node.type=type;node.depth=depth_of(s,s.depth);position(s,node.line,node.column);
    node.local=from_xml(local);node.value=from_xml(value);s.out->nodes.push_back(std::move(node));
}
// 內部子集內的註解與處理指示屬於 DOCTYPE，不另成節點。
inline void sax_comment(void* user,const xmlChar* value){
    auto& s=sax_of(user);if(s.stopped || s.ctxt->inSubset)return;
    try{push_simple(s,8,nullptr,value);}catch(...){stop(s,e_outofmemory);}
}
inline void sax_pi(void* user,const xmlChar* target,const xmlChar* data){
    auto& s=sax_of(user);if(s.stopped || s.ctxt->inSubset)return;
    try{push_simple(s,7,target,data);}catch(...){stop(s,e_outofmemory);}
}
struct XmlFree{void operator()(xmlChar* text)const{xmlFree(text);}};
inline void sax_start_element(void* user,const xmlChar* localname,const xmlChar* prefix,const xmlChar* uri,int namespace_count,const xmlChar** namespaces,
                              int attribute_count,int defaulted,const xmlChar** attributes){
    auto& s=sax_of(user);if(s.stopped)return;
    try{
        flush(s);
        if(s.options->fragment && !s.depth){++s.depth;s.empties.push_back(false);return;} // 合成根元素不回報
        Node node;node.type=1;node.depth=depth_of(s,s.depth);
        if(s.options->max_depth && node.depth+1>s.options->max_depth){stop(s,sc_e_maxelementdepth);return;}
        position(s,node.line,node.column);node.prefix=from_xml(prefix);node.local=from_xml(localname);node.uri=from_xml(uri);
        // <a/>：回呼時主文件的解析位置停在 "/>"；實體替換文字看不到原始位置，改在結束時判斷。
        if(const auto input=s.ctxt->input;!in_entity(s) && input && input->cur && input->end && input->end-input->cur>=2)node.empty=input->cur[0]=='/' && input->cur[1]=='>';
        // 命名空間宣告與 xmllite 相同回報為屬性：xmlns:p="uri" 為前置字 xmlns、區域名稱 p；預設命名空間的區域名稱為 xmlns。
        for(int i=0;i<namespace_count;++i){
            Attribute attribute;if(namespaces[2*i]){attribute.prefix=u"xmlns";attribute.local=from_xml(namespaces[2*i]);}else attribute.local=u"xmlns";
            attribute.uri=std::u16string(xmlns_uri);attribute.value=from_xml(namespaces[2*i+1]);attribute.line=node.line;attribute.column=node.column;
            node.attributes.push_back(std::move(attribute));
        }
        for(int i=0;i<attribute_count;++i){
            const xmlChar* const* item=attributes+5*i;const auto length=static_cast<int>(item[4]-item[3]);
            Attribute attribute;attribute.local=from_xml(item[0]);attribute.prefix=from_xml(item[1]);attribute.uri=from_xml(item[2]);
            attribute.is_default=i>=attribute_count-defaulted;attribute.line=node.line;attribute.column=node.column;
            const std::string_view raw(reinterpret_cast<const char*>(item[3]),static_cast<std::size_t>(std::max(0,length)));
            // 不替換實體時，libxml2 在屬性值保留 "&name;" 並把 '&' 本身寫成 "&#38;"：由 xmlStringLenDecodeEntities 還原（外部實體不展開）。
            if(raw.find('&')!=raw.npos){
                const std::unique_ptr<xmlChar,XmlFree> decoded(xmlStringLenDecodeEntities(s.ctxt,item[3],length,XML_SUBSTITUTE_REF,0,0,0));
                attribute.value=decoded?from_xml(decoded.get()):utf8_to_utf16_lossy(raw);
            }else attribute.value=utf8_to_utf16_lossy(raw);
            node.attributes.push_back(std::move(attribute));
        }
        const bool empty=node.empty;s.out->nodes.push_back(std::move(node));s.empties.push_back(empty);++s.depth;
    }catch(...){stop(s,e_outofmemory);}
}
inline void sax_end_element(void* user,const xmlChar* localname,const xmlChar* prefix,const xmlChar* uri){
    auto& s=sax_of(user);if(s.stopped || !s.depth)return;
    try{
        flush(s);--s.depth;const bool empty=!s.empties.empty() && s.empties.back();if(!s.empties.empty())s.empties.pop_back();
        if(s.options->fragment && !s.depth)return;
        auto& nodes=s.out->nodes;const auto depth=depth_of(s,s.depth);
        // 起始標籤即結束不另回報 EndElement（IsEmptyElement 為 TRUE）；實體替換文字內起始後立即結束者也視為空元素。
        if(!nodes.empty() && nodes.back().type==1 && nodes.back().depth==depth && (empty || in_entity(s))){nodes.back().empty=true;return;}
        Node node;node.type=15;node.depth=depth;position(s,node.line,node.column);node.prefix=from_xml(prefix);node.local=from_xml(localname);node.uri=from_xml(uri);
        nodes.push_back(std::move(node));
    }catch(...){stop(s,e_outofmemory);}
}
inline void sax_internal_subset(void* user,const xmlChar* name,const xmlChar* external,const xmlChar* system){
    auto& s=sax_of(user);if(s.stopped)return;
    if(!s.options->dtd){stop(s,wc_e_dtdprohibited);return;}
    try{
        flush(s);Node node;node.type=10;node.depth=0;position(s,node.line,node.column);node.local=from_xml(name);
        if(external){Attribute attribute;attribute.local=u"PUBLIC";attribute.value=from_xml(external);node.attributes.push_back(std::move(attribute));}
        if(system){Attribute attribute;attribute.local=u"SYSTEM";attribute.value=from_xml(system);node.attributes.push_back(std::move(attribute));}
        s.out->nodes.push_back(std::move(node));
    }catch(...){stop(s,e_outofmemory);return;}
    xmlSAX2InternalSubset(s.ctxt,name,external,system); // 只建立內部子集保存實體宣告；不設 externalSubset，外部 DTD 不載入
}
// 實體宣告與查詢沿用 libxml2 的 SAX2 實作（以主解析內容的 myDoc 保存）；回呼的 user 是 Sax，轉回解析內容再呼叫。
inline void sax_entity_decl(void* user,const xmlChar* name,int type,const xmlChar* public_id,const xmlChar* system_id,xmlChar* content){
    xmlSAX2EntityDecl(sax_of(user).ctxt,name,type,public_id,system_id,content);
}
inline xmlEntityPtr sax_get_entity(void* user,const xmlChar* name){return xmlSAX2GetEntity(sax_of(user).ctxt,name);}
inline xmlEntityPtr sax_get_parameter_entity(void* user,const xmlChar* name){return xmlSAX2GetParameterEntity(sax_of(user).ctxt,name);}
inline void sax_start_document(void* user){xmlSAX2StartDocument(sax_of(user).ctxt);}
// 內部一般實體的替換文字已在此回呼之前以事件就地送出；外部實體不載入，回報錯誤。
inline void sax_reference(void* user,const xmlChar* name){
    auto& s=sax_of(user);if(s.stopped)return;
    const auto entity=s.ctxt->myDoc && name?xmlGetDocEntity(s.ctxt->myDoc,name):nullptr;
    if(!entity || entity->etype!=XML_INTERNAL_GENERAL_ENTITY)stop(s,wc_e_syntax);
}
inline void sax_error(void* user,xmlErrorPtr error){
    auto& s=sax_of(user);if(!error || error->level<XML_ERR_ERROR)return;
    const std::string_view message=error->message?error->message:"";
    if(error->domain==XML_FROM_NAMESPACE){
        // libxml2 以錯誤等級回報命名空間名稱不是合法 URI（含空白、IRI 或相對 URI）；xmllite 不驗證命名空間名稱的 URI 語法，只有 XML_NS_ERR_* 中止解析。
        if(error->code==XML_WAR_NS_URI || error->code==XML_WAR_NS_URI_RELATIVE || error->code==XML_WAR_NS_COLUMN)return;
        stop(s,map_namespace_error(error->code,message));return;}
    if(error->level==XML_ERR_FATAL && !s.fatal){s.fatal=error->code;try{s.message.assign(message);}catch(...){}}
}
struct ParserFree{void operator()(xmlParserCtxtPtr context)const{if(context->myDoc){xmlFreeDoc(context->myDoc);context->myDoc=nullptr;}xmlFreeParserCtxt(context);}};
// 安全：不載入外部 DTD 或外部實體（XML_PARSE_NONET、不設 DTDLOAD／NOENT、不提供 externalSubset），內部一般實體依文件宣告就地展開；
// 沒有 DTD 時不會有實體增幅，加 XML_PARSE_HUGE 讓深度改由 MaxElementDepth、文字長度改由輸入上限控制；允許 DTD 時保留 libxml2 的增幅檢查，
// 另依 MaxEntityExpansion 計算展開的字元數。
inline ParseResult parse(const std::vector<std::uint8_t>& bytes,const ParseOptions& options){
    ParseResult out;
    // 宣告與 BOM 偵測用的前段文字（UTF-16 依 BOM 或 "<\0?\0" 樣式判斷）。
    std::u16string head;
    {
        const std::size_t count=std::min<std::size_t>(bytes.size(),512);
        const bool le=(count>=2 && bytes[0]==0xff && bytes[1]==0xfe) || (count>=4 && bytes[0]=='<' && bytes[1]==0 && bytes[2]=='?' && bytes[3]==0);
        const bool be=(count>=2 && bytes[0]==0xfe && bytes[1]==0xff) || (count>=4 && bytes[0]==0 && bytes[1]=='<' && bytes[2]==0 && bytes[3]=='?');
        if(le || be){for(std::size_t i=0;i+1<count;i+=2)head.push_back(static_cast<char16_t>(le?bytes[i]|bytes[i+1]<<8:bytes[i]<<8|bytes[i+1]));}
        else{std::size_t i=count>=3 && bytes[0]==0xef && bytes[1]==0xbb && bytes[2]==0xbf?3:0;for(;i<count;++i)head.push_back(static_cast<char16_t>(bytes[i]));}
        if(!head.empty() && head[0]==0xfeff)head.erase(0,1);
    }
    if(bytes.empty() || bytes.size()>static_cast<std::size_t>(INT_MAX)-64){out.error=mx_e_inputend;return out;}
    std::vector<std::uint8_t> wrapped;const std::vector<std::uint8_t>* source=&bytes;bool utf8=!options.encoding.empty();std::size_t removed=0;
    if(options.fragment){
        // ConformanceLevel_Fragment：允許多個頂層元素與頂層文字（外部已剖析實體：TextDecl? content）。先轉成 UTF-8（UTF-16 依 BOM／樣式判斷，
        // 其餘依宣告的 encoding），開頭的宣告回報為 XmlDeclaration 後自文字移除，再包一層合成根元素。
        auto declared=declaration(head);std::string text;
        const bool le=(bytes.size()>=2 && bytes[0]==0xff && bytes[1]==0xfe) || (bytes.size()>=2 && bytes[0]=='<' && bytes[1]==0);
        const bool be=(bytes.size()>=2 && bytes[0]==0xfe && bytes[1]==0xff) || (bytes.size()>=2 && bytes[0]==0 && bytes[1]=='<');
        const auto decode_to=[&](const std::string& name)->bool{const auto decoded=decode(bytes,name);if(!decoded)return false;text=utf16_to_utf8_lossy(*decoded);return true;};
        if(!options.encoding.empty() && options.encoding!="UTF-8"){if(!decode_to(options.encoding)){out.error=mx_e_encoding;return out;}}
        else if(options.encoding.empty() && (le || be)){if(!decode_to(le?"UTF-16LE":"UTF-16BE")){out.error=mx_e_encoding;return out;}}
        else if(options.encoding.empty() && declared){
            std::string name;for(const auto& attribute:declared->attributes)if(attribute.local==u"encoding")name=utf16_to_utf8_lossy(attribute.value);
            const auto icu=name.empty()?std::string("UTF-8"):icu_name(0,name);
            if(icu=="UTF-8" || icu.starts_with("UTF-16") || icu.starts_with("UTF-32"))text.assign(bytes.begin(),bytes.end()); // 位元組本身是 ASCII 相容：宣告不可信時照 UTF-8
            else if(!decode_to(icu)){out.error=mx_e_encoding;return out;}
        }else text.assign(bytes.begin(),bytes.end());
        if(text.starts_with("\xef\xbb\xbf"))text.erase(0,3);
        if(declared){
            if(const auto end=text.find("?>");text.starts_with("<?xml") && end!=text.npos){removed=end+2;text.erase(0,removed);}
            out.nodes.push_back(std::move(*declared));
        }
        wrapped.reserve(text.size()+fragment_open.size()+fragment_close.size());
        wrapped.insert(wrapped.end(),fragment_open.begin(),fragment_open.end());wrapped.insert(wrapped.end(),text.begin(),text.end());
        wrapped.insert(wrapped.end(),fragment_close.begin(),fragment_close.end());source=&wrapped;utf8=true;
    }else if(auto node=declaration(head))out.nodes.push_back(std::move(*node));
    xmlInitParser();
    const std::unique_ptr<xmlParserCtxt,ParserFree> context(xmlCreateMemoryParserCtxt(reinterpret_cast<const char*>(source->data()),static_cast<int>(source->size())));
    if(!context || !context->sax){out.error=e_outofmemory;return out;}
    xmlSAXHandler handler{};handler.initialized=XML_SAX2_MAGIC;
    handler.startDocument=sax_start_document;handler.internalSubset=sax_internal_subset;handler.entityDecl=sax_entity_decl;
    handler.getEntity=sax_get_entity;handler.getParameterEntity=sax_get_parameter_entity;handler.reference=sax_reference;
    handler.startElementNs=sax_start_element;handler.endElementNs=sax_end_element;handler.characters=sax_characters;
    handler.ignorableWhitespace=sax_characters;handler.cdataBlock=sax_cdata;handler.comment=sax_comment;
    handler.processingInstruction=sax_pi;handler.serror=sax_error;
    *context->sax=handler;
    Sax sax;sax.options=&options;sax.out=&out;sax.ctxt=context.get();sax.removed=removed;context->userData=&sax;
    // 已轉成 UTF-8 的輸入（指定編碼或片段）忽略文件內的 encoding 宣告，避免 libxml2 依宣告再解碼一次。
    int flags=XML_PARSE_NONET|XML_PARSE_NOERROR|XML_PARSE_NOWARNING;
    if(utf8)flags|=XML_PARSE_IGNORE_ENC;
    if(!options.dtd)flags|=XML_PARSE_HUGE;
    (void)xmlCtxtUseOptions(context.get(),flags);
    (void)xmlParseDocument(context.get());
    try{flush(sax);}catch(...){if(!out.error)out.error=e_outofmemory;} // 錯誤前累積的文字仍先回報
    if(!out.error && sax.fatal)out.error=map_error(sax.fatal,sax.message);
    else if(!out.error && !context->wellFormed)out.error=wc_e_syntax;
    return out;
}
// 寫入器的跳脫（與 xmllite 相同）：文字跳脫 < & >；屬性值另跳脫雙引號。
inline std::u16string escape(std::u16string_view text,bool attribute){
    std::u16string out;out.reserve(text.size());
    for(const auto c:text){
        if(c==u'&')out+=u"&amp;";else if(c==u'<')out+=u"&lt;";else if(c==u'>')out+=u"&gt;";
        else if(attribute && c==u'"')out+=u"&quot;";else out.push_back(c);
    }
    return out;
}
inline std::u16string decimal(std::uint32_t value){std::u16string out;do{out.insert(out.begin(),static_cast<char16_t>(u'0'+value%10));value/=10;}while(value);return out;}
// 名稱檢查（WriteName、WriteEntityRef 等）：交給 libxml2 的 XML 1.0 名稱規則。
inline bool valid_name(std::u16string_view name,bool token){
    if(name.empty())return false;const auto utf8=utf16_to_utf8_lossy(name);
    const auto* text=reinterpret_cast<const xmlChar*>(utf8.c_str());return (token?xmlValidateNMToken(text,0):xmlValidateName(text,0))==0;
}
// 元素與屬性的前置字、區域名稱（NCName：不含冒號的 XML 名稱）。
inline bool valid_ncname(std::u16string_view name){
    if(name.empty())return false;const auto utf8=utf16_to_utf8_lossy(name);return xmlValidateNCName(reinterpret_cast<const xmlChar*>(utf8.c_str()),0)==0;
}
// DOCTYPE 的公開識別字（PubidChar）。
inline bool pubid_char(char16_t c){
    if((c>=u'a' && c<=u'z') || (c>=u'A' && c<=u'Z') || (c>=u'0' && c<=u'9'))return true;
    return std::u16string_view(u" \r\n-'()+,./:=?;!*#@$_%").find(c)!=std::u16string_view::npos;
}
inline std::u16string hex(std::uint32_t value){constexpr char16_t digits[]=u"0123456789ABCDEF";std::u16string out;do{out.insert(out.begin(),digits[value&15]);value>>=4;}while(value);return out;}
}
