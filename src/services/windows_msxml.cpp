#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "service_callback_task.hpp"
#include <libxml/parser.h>
#include <libxml/tree.h>
#include <libxml/xpath.h>
#include <libxml/xpathInternals.h>
#include <libxml/xmlschemas.h>
#include <libxml/xmlerror.h>
#include <libxml/xmlreader.h>
#include <libxml/entities.h>
#include <libxml/SAX2.h>
#include <libxml/parserInternals.h>
#include "ansi_codepage.hpp"
#include "mlang_conversion.hpp"
#include <algorithm>
#include <array>
#include <climits>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <functional>

namespace x64arm {
namespace {
#include "msxml_vtables.inc"
#include "xmllite_support.inc"
constexpr std::uint32_t invalid=0x80070057U, pointer_error=0x80004003U, no_interface=0x80004002U, e_fail=0x80004005U, e_notimpl=0x80004001U, out_of_memory=0x8007000eU;
constexpr std::size_t max_document_bytes=32U*1024U*1024U;
struct XmlError {std::uint32_t code;};
void require(bool value,std::uint32_t code=invalid){if(!value)throw XmlError{code};}
std::string guid(const GuestMemory& memory,std::uint64_t address){
    if(!address)return {};constexpr char hex[]="0123456789abcdef";std::string result;
    for(unsigned offset:std::array<unsigned,16>{3,2,1,0,5,4,7,6,8,9,10,11,12,13,14,15}){
        if(result.size()==8 || result.size()==13 || result.size()==18 || result.size()==23)result+='-';
        const auto byte=memory.load(GuestAddress{address+offset},8);result+=hex[byte>>4];result+=hex[byte&15];
    }return result;
}
// MSXML 類別：DOM 文件依版本決定安全預設；綱要快取只登錄支援 XSD 的 4.0／6.0（3.0 以前只有 XDR）。
struct MsxmlClass {std::string_view id;bool schemas;unsigned version;};
constexpr MsxmlClass msxml_classes[]{
    {"2933bf90-7b36-11d2-b20e-00c04f983e60",false,3},{"2933bf91-7b36-11d2-b20e-00c04f983e60",false,3},
    {"f5078f1b-c551-11d3-89b9-0000f81fe221",false,3},{"f5078f1c-c551-11d3-89b9-0000f81fe221",false,3},
    {"f5078f32-c551-11d3-89b9-0000f81fe221",false,3},{"f5078f33-c551-11d3-89b9-0000f81fe221",false,3},
    {"88d969c0-f192-11d4-a65f-0040963251e5",false,4},{"88d969c1-f192-11d4-a65f-0040963251e5",false,4},
    {"88d96a05-f192-11d4-a65f-0040963251e5",false,6},{"88d96a06-f192-11d4-a65f-0040963251e5",false,6},
    {"88d969c2-f192-11d4-a65f-0040963251e5",true,4},{"88d96a07-f192-11d4-a65f-0040963251e5",true,6},
};
const MsxmlClass* msxml_class(std::string_view id){for(const auto& item:msxml_classes)if(item.id==id)return &item;return nullptr;}
std::string node_name(xmlNodePtr node){
    switch(node->type){case XML_DOCUMENT_NODE:return "#document";case XML_TEXT_NODE:return "#text";case XML_COMMENT_NODE:return "#comment";
    case XML_CDATA_SECTION_NODE:return "#cdata-section";case XML_DOCUMENT_FRAG_NODE:return "#document-fragment";default:break;}
    std::string result;if(node->ns && node->ns->prefix){result=reinterpret_cast<const char*>(node->ns->prefix);result+=':';}
    if(node->name)result+=reinterpret_cast<const char*>(node->name);return result;
}
std::string content(xmlNodePtr node){const auto value=xmlNodeGetContent(node);std::string result=value?reinterpret_cast<const char*>(value):"";xmlFree(value);return result;}
std::string href(xmlNodePtr node){return node && node->ns && node->ns->href?reinterpret_cast<const char*>(node->ns->href):"";}
xmlNodePtr attribute_by_name(xmlNodePtr element,std::string_view name){
    for(auto attribute=element->properties;attribute;attribute=attribute->next)if(node_name(reinterpret_cast<xmlNodePtr>(attribute))==name)return reinterpret_cast<xmlNodePtr>(attribute);return nullptr;
}
xmlNodePtr attribute_by_qualified(xmlNodePtr element,std::string_view local,std::string_view uri){
    for(auto attribute=element->properties;attribute;attribute=attribute->next){const auto node=reinterpret_cast<xmlNodePtr>(attribute);
        if(node->name && std::string_view(reinterpret_cast<const char*>(node->name))==local && href(node)==uri)return node;}return nullptr;
}
struct Tree {
    xmlDocPtr doc{xmlNewDoc(BAD_CAST "1.0")};std::set<xmlNodePtr> detached;
    // SelectionNamespaces 是文件屬性，同一棵樹的節點執行 XPath 時共用。
    std::string selection_namespaces;
    ~Tree(){for(auto node:detached)xmlFreeNode(node);xmlFreeDoc(doc);}
    Tree()=default;Tree(const Tree&)=delete;
};
struct ParseFailure {std::uint32_t code{};std::string reason,url,source;std::int32_t line{},column{},offset{};};
struct SchemaEntry {std::string ns,xsd;std::shared_ptr<xmlSchema> compiled;};
// 綱要集合由快取物件與引用它的文件共用（putref_schemas 之後的修改同樣影響驗證）。
struct SchemaSet {std::vector<SchemaEntry> entries;bool validate_on_load{true};unsigned version{6};};
void capture_error(void* user,xmlErrorPtr error){
    auto& failure=*static_cast<ParseFailure*>(user);if(failure.code || !error)return;
    failure.code=e_fail;failure.reason=error->message?error->message:"";while(!failure.reason.empty() && (failure.reason.back()=='\n' || failure.reason.back()=='\r'))failure.reason.pop_back();
    failure.reason+="\r\n";failure.line=error->line;failure.column=error->int2;
}
void fail(ParseFailure& failure,std::string reason){failure.code=e_fail;failure.reason=std::move(reason)+"\r\n";}
// 編譯前自行檢查根元素、targetNamespace 與外部引用：include／import／redefine 的 schemaLocation
// 若交給 libxml2 會直接讀宿主檔案，不經虛擬磁碟，因此拒絕。
std::shared_ptr<xmlSchema> compile_schema(const SchemaEntry& entry,ParseFailure& failure){
    if(entry.xsd.size()>max_document_bytes){fail(failure,"The schema is too large.");return {};}
    const auto doc=xmlReadMemory(entry.xsd.data(),static_cast<int>(entry.xsd.size()),nullptr,nullptr,XML_PARSE_NONET|XML_PARSE_NOERROR|XML_PARSE_NOWARNING);
    if(!doc){fail(failure,"The schema is not well-formed XML.");return {};}
    const std::unique_ptr<xmlDoc,decltype(&xmlFreeDoc)> holder(doc,&xmlFreeDoc);
    constexpr std::string_view xsd_ns="http://www.w3.org/2001/XMLSchema";const auto root=xmlDocGetRootElement(doc);
    if(!root || href(root)!=xsd_ns || xmlStrcmp(root->name,BAD_CAST "schema")){fail(failure,"The document is not an XML schema.");return {};}
    const auto target=xmlGetProp(root,BAD_CAST "targetNamespace");const std::string target_ns=target?reinterpret_cast<const char*>(target):"";xmlFree(target);
    if(target_ns!=entry.ns){fail(failure,"The namespace '"+entry.ns+"' does not match the targetNamespace '"+target_ns+"' of the schema.");return {};}
    bool external=false;std::function<void(xmlNodePtr)> scan=[&](xmlNodePtr node){for(;node && !external;node=node->next){
        if(node->type==XML_ELEMENT_NODE && href(node)==xsd_ns && (!xmlStrcmp(node->name,BAD_CAST "include") || !xmlStrcmp(node->name,BAD_CAST "import") || !xmlStrcmp(node->name,BAD_CAST "redefine")) && xmlHasProp(node,BAD_CAST "schemaLocation"))external=true;
        scan(node->children);}};
    scan(root->children);if(external){fail(failure,"External schema references are not supported.");return {};}
    const auto parser=xmlSchemaNewMemParserCtxt(entry.xsd.data(),static_cast<int>(entry.xsd.size()));if(!parser)throw XmlError{out_of_memory};
    xmlSchemaSetParserStructuredErrors(parser,capture_error,&failure);const auto schema=xmlSchemaParse(parser);xmlSchemaFreeParserCtxt(parser);
    if(!schema){if(!failure.code)fail(failure,"The schema could not be compiled.");return {};}
    return std::shared_ptr<xmlSchema>(schema,&xmlSchemaFree);
}
// 以根元素（或指定元素）的命名空間挑選綱要；沒有對應綱要即驗證失敗，與 MSXML 一致。
bool validate_with(SchemaSet& schemas,xmlDocPtr doc,xmlNodePtr target,ParseFailure& failure){
    const bool whole=target->type==XML_DOCUMENT_NODE;const auto root=whole?xmlDocGetRootElement(doc):target;
    if(!root){fail(failure,"Validate failed because the document does not contain exactly one root node.");return false;}
    if(root->type!=XML_ELEMENT_NODE){fail(failure,"Validate failed because the node is not an element.");return false;}
    const auto uri=href(root);const auto entry=std::find_if(schemas.entries.begin(),schemas.entries.end(),[&](const SchemaEntry& item){return item.ns==uri;});
    if(entry==schemas.entries.end()){fail(failure,"Validate failed because the root element had no associated DTD/schema.");return false;}
    if(!entry->compiled){entry->compiled=compile_schema(*entry,failure);if(!entry->compiled)return false;}
    const auto context=xmlSchemaNewValidCtxt(entry->compiled.get());if(!context)throw XmlError{out_of_memory};
    xmlSchemaSetValidStructuredErrors(context,capture_error,&failure);
    const auto status=whole?xmlSchemaValidateDoc(context,doc):xmlSchemaValidateOneElement(context,root);xmlSchemaFreeValidCtxt(context);
    if(status && !failure.code)fail(failure,"The document failed schema validation.");return status==0;
}
}
struct MsxmlState {
    enum Kind {Node,Document,List,Element,Factory,Map,Attribute,ParseError,Schemas};
    struct Object {
        Kind kind{Node};unsigned references{1};std::shared_ptr<Tree> tree;xmlNodePtr node{};
        xmlNodePtr list_root{};std::string tag;bool descendants{};std::vector<xmlNodePtr> selected;bool xpath{};std::size_t cursor{};
        bool preserve{},async{true},validate{true},externals{};std::string url;
        // MSXML 版本與第二層 DOM 屬性；Factory 另記它要建立的類別。
        unsigned version{3};bool schema_class{},prohibit_dtd{};std::string selection_language{"XSLPattern"};std::map<std::string,std::int64_t> properties;
        std::shared_ptr<SchemaSet> schemas;ParseFailure failure;
    };
    std::map<std::uint64_t,Object> objects;std::map<Kind,std::uint64_t> tables;unsigned server_locks{};
};
// WindowsServices 解構時呼叫：移除以該實例為鍵的 xmllite 狀態（vtable 與物件位址只在原客體記憶體有效）。
void xmllite_forget(const void* owner){xmllite::forget(owner);}
namespace {
std::span<const WindowsServiceDescriptor> attribute_methods(){
    static const auto table=[]{std::vector<WindowsServiceDescriptor> out(std::begin(node_methods),std::end(node_methods));
        out.push_back({"internal-msxml","get_name",2});out.push_back({"internal-msxml","get_value",2});out.push_back({"internal-msxml","put_value",2,0,2});return out;}();
    return table;
}
// 狀態複本隔離：每棵樹與綱要集合只複製一次，同一服務內的節點仍保持 COM 身分與別名。
MsxmlState& own_msxml(std::shared_ptr<MsxmlState>& state){
    if(!state)state=std::make_shared<MsxmlState>();
    if(state.use_count()>1){
        auto next=std::make_shared<MsxmlState>(*state);std::map<const Tree*,std::shared_ptr<Tree>> trees;std::map<xmlNodePtr,xmlNodePtr> nodes;
        std::map<const SchemaSet*,std::shared_ptr<SchemaSet>> sets;
        std::function<void(xmlNodePtr,xmlNodePtr)> pairs=[&](xmlNodePtr a,xmlNodePtr b){for(;a && b;a=a->next,b=b->next){nodes[a]=b;
            if(a->type==XML_ELEMENT_NODE)pairs(reinterpret_cast<xmlNodePtr>(a->properties),reinterpret_cast<xmlNodePtr>(b->properties));
            if(a->type!=XML_ENTITY_REF_NODE)pairs(a->children,b->children);}};
        for(auto& [handle,o]:next->objects){(void)handle;
            if(o.schemas){const auto old=o.schemas.get();if(!sets.contains(old))sets[old]=std::make_shared<SchemaSet>(*old);o.schemas=sets.at(old);}
            if(!o.tree)continue;const auto old=o.tree.get();if(!trees.contains(old)){
                auto replacement=std::make_shared<Tree>();xmlFreeDoc(replacement->doc);replacement->doc=xmlCopyDoc(old->doc,1);require(replacement->doc,out_of_memory);replacement->selection_namespaces=old->selection_namespaces;
                nodes[reinterpret_cast<xmlNodePtr>(old->doc)]=reinterpret_cast<xmlNodePtr>(replacement->doc);pairs(old->doc->children,replacement->doc->children);
                for(auto detached:old->detached){auto copy=xmlDocCopyNode(detached,replacement->doc,1);require(copy,out_of_memory);replacement->detached.insert(copy);nodes[detached]=copy;
                    if(detached->type==XML_ELEMENT_NODE)pairs(reinterpret_cast<xmlNodePtr>(detached->properties),reinterpret_cast<xmlNodePtr>(copy->properties));pairs(detached->children,copy->children);}
                trees[old]=replacement;
            }o.tree=trees.at(old);if(o.node)o.node=nodes.at(o.node);if(o.list_root)o.list_root=nodes.at(o.list_root);for(auto& n:o.selected)n=nodes.at(n);
        }state=std::move(next);
    }
    return *state;
}
// 解析並依 validateOnParse／schemas／ProhibitDTD 驗證；失敗時文件變成空白並保留 parseError。
bool parse_document(MsxmlState::Object& o,std::string_view data,std::string url,const char* encoding){
    require(data.size()<=max_document_bytes,e_fail);
    auto next=std::make_shared<Tree>();require(next->doc,out_of_memory);if(o.tree)next->selection_namespaces=o.tree->selection_namespaces;
    o.failure={};o.failure.url=url;const auto context=xmlNewParserCtxt();require(context,out_of_memory);
    auto parsed=xmlCtxtReadMemory(context,data.data(),static_cast<int>(data.size()),nullptr,encoding,XML_PARSE_NONET|XML_PARSE_NOERROR|XML_PARSE_NOWARNING|(o.preserve?0:XML_PARSE_NOBLANKS));
    if(!parsed){capture_error(&o.failure,xmlCtxtGetLastError(context));if(!o.failure.code)fail(o.failure,"The XML document could not be parsed.");}
    xmlFreeParserCtxt(context);
    if(parsed && o.prohibit_dtd && parsed->intSubset){fail(o.failure,"DTD is prohibited.");xmlFreeDoc(parsed);parsed=nullptr;}
    if(parsed && o.validate && o.schemas && !o.schemas->entries.empty() && !validate_with(*o.schemas,parsed,reinterpret_cast<xmlNodePtr>(parsed),o.failure)){xmlFreeDoc(parsed);parsed=nullptr;}
    o.failure.url=std::move(url);
    // 舊節點由各 COM 介面的 shared tree 保活；載入不使既有節點失效。
    if(parsed){xmlFreeDoc(next->doc);next->doc=parsed;}o.tree=std::move(next);o.node=reinterpret_cast<xmlNodePtr>(o.tree->doc);
    return parsed!=nullptr;
}
std::string serialize(xmlDocPtr doc){
    xmlChar* buffer=nullptr;int size=0;xmlDocDumpMemory(doc,&buffer,&size);require(buffer,out_of_memory);std::string result(reinterpret_cast<const char*>(buffer),static_cast<std::size_t>(size));xmlFree(buffer);return result;
}
}
std::span<const WindowsServiceDescriptor> msxml_service_descriptors(){
    static const auto descriptors=[](){std::vector<WindowsServiceDescriptor> out;
        for(auto table:{std::span<const WindowsServiceDescriptor>(node_methods),std::span<const WindowsServiceDescriptor>(document_methods),std::span<const WindowsServiceDescriptor>(list_methods),std::span<const WindowsServiceDescriptor>(element_methods),
                std::span<const WindowsServiceDescriptor>(map_methods),std::span<const WindowsServiceDescriptor>(parse_error_methods),std::span<const WindowsServiceDescriptor>(schema_methods),attribute_methods()})
            for(const auto& item:table)if(std::none_of(out.begin(),out.end(),[&](auto& current){return current.symbol==item.symbol;}))out.push_back(item);
        out.push_back({"internal-msxml","CreateInstance",4});out.push_back({"internal-msxml","LockServer",2});
        // xmllite.dll 匯出與其 COM 物件方法（同一服務入口；以 family 與 symbol 去重，避免與 MSXML 同名方法互相吃掉）。
        for(auto table:{std::span<const WindowsServiceDescriptor>(xmllite::exports),std::span<const WindowsServiceDescriptor>(xmllite::reader_methods),std::span<const WindowsServiceDescriptor>(xmllite::writer_methods)})
            for(const auto& item:table)if(std::none_of(out.begin(),out.end(),[&](auto& current){return current.family==item.family && current.symbol==item.symbol;}))out.push_back(item);
        return out;
    }();return descriptors;
}
bool WindowsServices::begin_msxml_com(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);
    // 不同版本的 schema／安全預設不可任意混用，由類別表決定版本。
    if(!msxml_class(guid(memory,arg(0))))return false;
    (void)invoke_msxml(state,memory,service);return true;
}
std::optional<std::uint32_t> WindowsServices::invoke_msxml(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(service.family=="internal-xmllite" || service.family=="xmllite.dll"){
#include "xmllite_methods.inc"
    }
    using Kind=MsxmlState::Kind;const WindowsCall arg(state,memory,service);const auto name=service.symbol;
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);std::uint32_t result=0;const unsigned variant_size=x86_?16U:24U;
    const auto output=[&](std::uint64_t at,std::uint64_t value){require(at,pointer_error);memory.store(GuestAddress{at},bits,value);};
    const auto output32=[&](std::uint64_t at,std::uint64_t value){require(at,pointer_error);memory.store(GuestAddress{at},32,value);};
    const auto text=[&](std::uint64_t at){return at?utf16_to_utf8(read_utf16(memory,GuestAddress{at},16*1024*1024)):std::string{};};
    const auto bstr=[&](std::uint64_t at,std::string_view value){const auto bytes=utf16_bytes(utf8_to_utf16(value));const auto pointer=allocate_bstr(memory,bytes.size()-2,std::span(bytes).first(bytes.size()-2));require(pointer,out_of_memory);output(at,pointer);};
    // VARIANT：VT_VARIANT|VT_BYREF 先解參考；VT_BYREF 的 BSTR／介面再取一次值。
    const auto variant_at=[&](std::uint64_t at){require(at,pointer_error);if(memory.load(GuestAddress{at},16)==0x400cU){at=memory.load(GuestAddress{at+8},bits);require(at,pointer_error);}return at;};
    const auto variant_type=[&](std::uint64_t at){return static_cast<std::uint16_t>(memory.load(GuestAddress{variant_at(at)},16));};
    const auto variant_value=[&](std::uint64_t at){at=variant_at(at);const auto type=memory.load(GuestAddress{at},16);auto value=memory.load(GuestAddress{at+8},bits);if(type&0x4000U){require(value,pointer_error);value=memory.load(GuestAddress{value},(type&0xfffU)==11U || (type&0xfffU)==2U?16:(type&0xfffU)==3U || (type&0xfffU)==19U || (type&0xfffU)==22U || (type&0xfffU)==23U?32:bits);}return value;};
    const auto variant_text=[&](std::uint64_t at){const auto type=variant_type(at)&0xbfffU;require(type==8,0x80020005U);return text(variant_value(at));};
    const auto variant_object=[&](std::uint64_t at)->std::uint64_t{const auto type=variant_type(at)&0xbfffU;return type==9 || type==13?variant_value(at):0;};
    const auto variant_int=[&](std::uint64_t at)->std::int64_t{
        const auto type=variant_type(at)&0xbfffU;const auto value=variant_value(at);
        if(type==11)return static_cast<std::uint16_t>(value)?1:0;if(type==2)return static_cast<std::int16_t>(value);if(type==3 || type==22)return static_cast<std::int32_t>(value);if(type==19 || type==23 || type==18 || type==17)return static_cast<std::int64_t>(value&(type==17?0xffU:type==18?0xffffU:0xffffffffU));
        if(type==8){const auto value_text=text(value);if(value_text=="true" || value_text=="-1")return 1;if(value_text=="false" || value_text=="0")return 0;}
        throw XmlError{0x80020005U};
    };
    const auto variant_out=[&](std::uint64_t at,std::uint16_t type,std::uint64_t value){require(at,pointer_error);memory.write(GuestAddress{at},std::vector<std::uint8_t>(variant_size));memory.store(GuestAddress{at},16,type);
        if(type==11)memory.store(GuestAddress{at+8},16,value);else if(type==3)memory.store(GuestAddress{at+8},32,value);else if(type!=0 && type!=1)memory.store(GuestAddress{at+8},bits,value);};
    const auto variant_bstr=[&](std::uint64_t at,std::string_view value){variant_out(at,0,0);memory.store(GuestAddress{at},16,8);bstr(at+8,value);};
    try{
        auto& bridge=own_msxml(msxml_);
        const auto create=[&](MsxmlState::Object object){
            require(bridge.objects.size()<65536,out_of_memory);
            if(!bridge.tables.contains(object.kind)){
                static constexpr WindowsServiceDescriptor factory_methods[]={{"internal-msxml","QueryInterface",3},{"internal-msxml","AddRef",1},{"internal-msxml","Release",1},{"internal-msxml","CreateInstance",4},{"internal-msxml","LockServer",2}};
                std::span<const WindowsServiceDescriptor> table;
                switch(object.kind){
                case Kind::Document:table=document_methods;break;case Kind::List:table=list_methods;break;case Kind::Element:table=element_methods;break;
                case Kind::Factory:table=factory_methods;break;case Kind::Map:table=map_methods;break;case Kind::Attribute:table=attribute_methods();break;
                case Kind::ParseError:table=parse_error_methods;break;case Kind::Schemas:table=schema_methods;break;default:table=node_methods;break;}
                const auto address=runtime_allocate(memory,{},table.size()*unit);for(unsigned i=0;i<table.size();++i)memory.store(GuestAddress{address+i*unit},bits,resolve(table[i].family,table[i].symbol).value);bridge.tables[object.kind]=address;
            }
            const auto pointer=allocate_heap(memory,unit);require(pointer,out_of_memory);memory.store(GuestAddress{pointer},bits,bridge.tables.at(object.kind));bridge.objects.emplace(pointer,std::move(object));return pointer;
        };
        const auto node_object=[&](const std::shared_ptr<Tree>& tree,xmlNodePtr node)->std::uint64_t{
            if(!node)return 0;for(auto& [pointer,o]:bridge.objects)if(o.kind!=Kind::List && o.kind!=Kind::Factory && o.kind!=Kind::Map && o.tree==tree && o.node==node){++o.references;return pointer;}
            MsxmlState::Object o;o.tree=tree;o.node=node;o.kind=node->type==XML_DOCUMENT_NODE?Kind::Document:node->type==XML_ELEMENT_NODE?Kind::Element:node->type==XML_ATTRIBUTE_NODE?Kind::Attribute:Kind::Node;return create(std::move(o));
        };
        const auto schemas_object=[&](const std::shared_ptr<SchemaSet>& set)->std::uint64_t{
            for(auto& [pointer,o]:bridge.objects)if(o.kind==Kind::Schemas && o.schemas==set){++o.references;return pointer;}
            MsxmlState::Object o;o.kind=Kind::Schemas;o.schemas=set;o.version=set->version;return create(std::move(o));
        };
        const auto error_object=[&](const ParseFailure& failure){MsxmlState::Object o;o.kind=Kind::ParseError;o.failure=failure;return create(std::move(o));};
        const auto supported=[&](const MsxmlState::Object& o,const std::string& iid){
            if(iid=="00000000-0000-0000-c000-000000000046")return true;
            if(o.kind==Kind::Factory)return iid=="00000001-0000-0000-c000-000000000046";
            if(iid=="00020400-0000-0000-c000-000000000046")return true;
            if(o.kind==Kind::List)return iid=="2933bf82-7b36-11d2-b20e-00c04f983e60";
            if(o.kind==Kind::Map)return iid=="2933bf83-7b36-11d2-b20e-00c04f983e60";
            if(o.kind==Kind::ParseError)return iid=="3efaa426-272f-11d2-836f-0000f87a7782";
            if(o.kind==Kind::Schemas)return iid=="373984c8-b845-449b-91e7-45ac83036ade" || iid=="50ea08b0-dd1b-4664-9a50-c2f40f4bd79a";
            if(iid=="2933bf80-7b36-11d2-b20e-00c04f983e60")return true;
            if(o.kind==Kind::Document)return iid=="2933bf81-7b36-11d2-b20e-00c04f983e60" || iid=="2933bf95-7b36-11d2-b20e-00c04f983e60" || iid=="2933bf96-7b36-11d2-b20e-00c04f983e60";
            if(o.kind==Kind::Element)return iid=="2933bf86-7b36-11d2-b20e-00c04f983e60";
            return o.kind==Kind::Attribute && iid=="2933bf85-7b36-11d2-b20e-00c04f983e60";
        };
        // 取出附屬於此樹、尚未連結的屬性節點（setNamedItem／setAttributeNode 的參數）。
        const auto detached_attribute=[&](const MsxmlState::Object& owner,std::uint64_t pointer){
            const auto found=bridge.objects.find(pointer);require(found!=bridge.objects.end() && found->second.kind==Kind::Attribute && found->second.tree==owner.tree);
            const auto attribute=found->second.node;require(!attribute->parent,0x80004005U);return attribute;
        };
        const auto attach_attribute=[&](MsxmlState::Object& owner,xmlNodePtr element,xmlNodePtr attribute)->xmlNodePtr{
            // xmlAddChild 會釋放同名舊屬性；舊屬性可能已有 COM 物件，先移到 detached。
            auto old=attribute->ns?attribute_by_qualified(element,reinterpret_cast<const char*>(attribute->name),href(attribute)):attribute_by_name(element,node_name(attribute));
            if(old==attribute)return nullptr;if(old){xmlUnlinkNode(old);owner.tree->detached.insert(old);}
            owner.tree->detached.erase(attribute);require(xmlAddChild(element,attribute)==attribute,out_of_memory);return old;
        };
        const auto detach=[&](MsxmlState::Object& owner,xmlNodePtr node){xmlUnlinkNode(node);owner.tree->detached.insert(node);};
        // 取代文字內容：xmlNodeSetContent 對元素／屬性會把 & 當實體解析，也會釋放已暴露的 COM 子節點，
        // 因此舊子節點移到 detached，新值以未跳脫的文字節點加入。
        const auto set_text=[&](MsxmlState::Object& owner,xmlNodePtr target,const std::string& value){
            if(target->type!=XML_ELEMENT_NODE && target->type!=XML_ATTRIBUTE_NODE && target->type!=XML_DOCUMENT_FRAG_NODE){xmlNodeSetContent(target,BAD_CAST value.c_str());return;}
            while(target->children)detach(owner,target->children);
            if(value.empty())return;const auto made=xmlNewDocText(owner.tree->doc,BAD_CAST value.c_str());require(made,out_of_memory);made->parent=target;target->children=target->last=made;
        };
        if(name=="CoCreateInstance" || name=="CoGetClassObject" || name=="CreateInstance"){
            const bool factory=name=="CoGetClassObject",method=name=="CreateInstance";const auto out=arg(method?3:4);output(out,0);
            // 未初始化 COM 的執行緒在 MTA 存在時屬於隱含 MTA（CoIncrementMTAUsage 或其他 MTA 執行緒），可直接啟用元件。
            require(com_apartment(threads_.current).has_value() || mta_alive(),0x800401f0U);
            if(!method)require((arg(factory?1:2)&1U)!=0,0x80040154U);
            if(!factory)require(!arg(1),0x80040110U);else require(!arg(2),0x80004001U);
            unsigned version=3;bool schema_class=false;
            if(method){const auto found=bridge.objects.find(arg(0));require(found!=bridge.objects.end() && found->second.kind==Kind::Factory);version=found->second.version;schema_class=found->second.schema_class;}
            else{const auto info=msxml_class(guid(memory,arg(0)));require(info,0x80040154U);version=info->version;schema_class=info->schemas;}
            MsxmlState::Object o;o.version=version;o.schema_class=schema_class;
            if(factory)o.kind=Kind::Factory;
            else if(schema_class){o.kind=Kind::Schemas;o.schemas=std::make_shared<SchemaSet>();o.schemas->version=version;}
            else{o.kind=Kind::Document;o.tree=std::make_shared<Tree>();require(o.tree->doc,out_of_memory);o.node=reinterpret_cast<xmlNodePtr>(o.tree->doc);
                o.prohibit_dtd=version>=6;o.selection_language=version>=4?"XPath":"XSLPattern";}
            require(supported(o,guid(memory,arg(method?2:3))),no_interface);output(out,create(std::move(o)));
        }else{
            const auto found=bridge.objects.find(arg(0));require(found!=bridge.objects.end());auto& o=found->second;const auto node=o.node;
            if(name=="QueryInterface"){output(arg(2),0);require(supported(o,guid(memory,arg(1))),no_interface);++o.references;output(arg(2),arg(0));}
            else if(name=="AddRef")result=++o.references;
            else if(name=="Release"){result=--o.references;if(!result){bridge.objects.erase(found);(void)free_heap(memory,arg(0),state);}}
            else if(name=="GetTypeInfoCount"){require(arg(1),pointer_error);memory.store(GuestAddress{arg(1)},32,0);}
            else if(name=="GetTypeInfo")throw XmlError{0x8002000bU};
            else if(name=="LockServer"){require(o.kind==Kind::Factory);if(arg(1))++bridge.server_locks;else if(bridge.server_locks)--bridge.server_locks;}
            else if(o.kind==Kind::List){
                std::vector<xmlNodePtr> nodes=o.selected;if(!o.xpath){nodes.clear();std::function<void(xmlNodePtr)> scan=[&](xmlNodePtr n){for(;n;n=n->next){if(o.tag.empty() || (n->type==XML_ELEMENT_NODE && (o.tag=="*" || node_name(n)==o.tag)))nodes.push_back(n);if(o.descendants)scan(n->children);}};scan(o.list_root->children);}
                if(name=="get_length")output32(arg(1),nodes.size());
                else if(name=="reset")o.cursor=0;
                else if(name=="get_item" || name=="nextNode"){const auto index=name=="nextNode"?o.cursor++:static_cast<std::uint32_t>(arg(1));const auto at=arg(name=="nextNode"?1:2);output(at,index<nodes.size()?node_object(o.tree,nodes[index]):0);if(index>=nodes.size())result=1;}
                else throw HostCallFault("尚未實作 MSXML NodeList 方法："+std::string(name));
            }else if(o.kind==Kind::Map){
                const auto element=o.list_root;std::vector<xmlNodePtr> attributes;for(auto a=element->properties;a;a=a->next)attributes.push_back(reinterpret_cast<xmlNodePtr>(a));
                const auto give=[&](std::uint64_t at,xmlNodePtr value){output(at,node_object(o.tree,value));if(!value)result=1;};
                if(name=="get_length")output32(arg(1),attributes.size());
                else if(name=="reset")o.cursor=0;
                else if(name=="get_item" || name=="nextNode"){const auto index=name=="nextNode"?o.cursor++:static_cast<std::uint32_t>(arg(1));give(arg(name=="nextNode"?1:2),index<attributes.size()?attributes[index]:nullptr);}
                else if(name=="getNamedItem")give(arg(2),attribute_by_name(element,text(arg(1))));
                else if(name=="getQualifiedItem")give(arg(3),attribute_by_qualified(element,text(arg(1)),text(arg(2))));
                else if(name=="removeNamedItem" || name=="removeQualifiedItem"){
                    const bool qualified=name=="removeQualifiedItem";const auto out=arg(qualified?3:2);if(out)output(out,0);
                    const auto target=qualified?attribute_by_qualified(element,text(arg(1)),text(arg(2))):attribute_by_name(element,text(arg(1)));
                    if(target)detach(o,target);else result=1;if(out && target)output(out,node_object(o.tree,target));
                }else if(name=="setNamedItem"){
                    if(arg(2))output(arg(2),0);const auto attribute=detached_attribute(o,arg(1));(void)attach_attribute(o,element,attribute);if(arg(2))output(arg(2),node_object(o.tree,attribute));
                }else throw HostCallFault("尚未實作 MSXML NamedNodeMap 方法："+std::string(name));
            }else if(o.kind==Kind::ParseError){
                const auto& f=o.failure;
                if(name=="get_errorCode")output32(arg(1),f.code);
                else if(name=="get_url")bstr(arg(1),f.url);
                else if(name=="get_reason")bstr(arg(1),f.reason);
                else if(name=="get_srcText")bstr(arg(1),f.source);
                else if(name=="get_line")output32(arg(1),static_cast<std::uint32_t>(f.line));
                else if(name=="get_linepos")output32(arg(1),static_cast<std::uint32_t>(f.column));
                else if(name=="get_filepos")output32(arg(1),static_cast<std::uint32_t>(f.offset));
                else throw HostCallFault("尚未實作 MSXML ParseError 方法："+std::string(name));
            }else if(o.kind==Kind::Schemas){
                auto& set=*o.schemas;
                const auto put=[&](SchemaEntry entry){
                    if(set.validate_on_load){ParseFailure failure;entry.compiled=compile_schema(entry,failure);require(entry.compiled!=nullptr,e_fail);}
                    const auto same=std::find_if(set.entries.begin(),set.entries.end(),[&](const SchemaEntry& item){return item.ns==entry.ns;});
                    if(same!=set.entries.end())*same=std::move(entry);else set.entries.push_back(std::move(entry));
                };
                if(name=="add"){
                    SchemaEntry entry;entry.ns=text(arg(1));const auto type=variant_type(arg(2))&0xbfffU;
                    if(type==0 || type==1){std::erase_if(set.entries,[&](const SchemaEntry& item){return item.ns==entry.ns;});}
                    else if(type==8){
                        auto url=variant_text(arg(2));if(url.starts_with("file:///")){url.erase(0,8);std::replace(url.begin(),url.end(),'/','\\');}
                        const auto file=filesystem_.open_reader(url);require(!file.error,0x80070000U|file.error);const auto info=file.file->information();require(!info.error && info.metadata.size<=max_document_bytes,e_fail);
                        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(info.metadata.size));const auto read=file.file->read(bytes,0);require(!read.error && read.bytes==bytes.size(),e_fail);
                        entry.xsd.assign(bytes.begin(),bytes.end());put(std::move(entry));
                    }else{
                        const auto source=bridge.objects.find(variant_object(arg(2)));require(source!=bridge.objects.end());
                        if(source->second.kind==Kind::Schemas){const auto copy=source->second.schemas->entries;for(const auto& item:copy)put(item);}
                        else{require(source->second.kind==Kind::Document);entry.xsd=serialize(source->second.tree->doc);put(std::move(entry));}
                    }
                }else if(name=="addCollection"){
                    const auto source=bridge.objects.find(arg(1));require(source!=bridge.objects.end() && source->second.kind==Kind::Schemas);const auto copy=source->second.schemas->entries;for(const auto& item:copy)put(item);
                }else if(name=="get"){
                    // MSXML 6.0 不支援 get；4.0 回傳綱要文件。
                    output(arg(2),0);require(set.version<6,e_notimpl);const auto ns=text(arg(1));
                    const auto entry=std::find_if(set.entries.begin(),set.entries.end(),[&](const SchemaEntry& item){return item.ns==ns;});
                    if(entry==set.entries.end())result=1;else{MsxmlState::Object document;document.kind=Kind::Document;document.version=set.version;document.selection_language="XPath";
                        require(parse_document(document,entry->xsd,{},nullptr),e_fail);output(arg(2),create(std::move(document)));}
                }else if(name=="remove"){const auto ns=text(arg(1));std::erase_if(set.entries,[&](const SchemaEntry& item){return item.ns==ns;});}
                else if(name=="get_length")output32(arg(1),set.entries.size());
                else if(name=="get_namespaceURI@schemas"){const auto index=static_cast<std::int32_t>(arg(1));require(arg(2),pointer_error);output(arg(2),0);require(index>=0 && static_cast<std::size_t>(index)<set.entries.size(),e_fail);bstr(arg(2),set.entries[static_cast<std::size_t>(index)].ns);}
                else if(name=="validate@schemas"){for(auto& entry:set.entries)if(!entry.compiled){ParseFailure failure;entry.compiled=compile_schema(entry,failure);require(entry.compiled!=nullptr,e_fail);}}
                else if(name=="put_validateOnLoad")set.validate_on_load=static_cast<std::uint16_t>(arg(1))!=0;
                else if(name=="get_validateOnLoad"){require(arg(1),pointer_error);memory.store(GuestAddress{arg(1)},16,set.validate_on_load?0xffff:0);}
                else throw HostCallFault("尚未實作 MSXML SchemaCollection 方法："+std::string(name));
            }else if(name=="load" || name=="loadXML"){
                require(o.kind==Kind::Document);require(arg(2),pointer_error);
                // 客體串流經服務續行完成後會重新進入本服務取回結果；重播時不可再清除協程已寫入的 isSuccessful。
                const bool guest_stream=name=="load" && ((variant_type(arg(1))&0xbfffU)==9 || (variant_type(arg(1))&0xbfffU)==13) && !bridge.objects.contains(variant_object(arg(1)));
                if(!guest_stream)memory.store(GuestAddress{arg(2)},16,0);
                std::string data,url;const char* encoding=nullptr;
                // loadXML 的字串已是 Unicode，忽略 XML 宣告中的 encoding。
                if(name=="loadXML"){data=text(arg(1));encoding="UTF-8";}
                else if(const auto type=variant_type(arg(1))&0xbfffU;type==9 || type==13){
                    const auto source=bridge.objects.find(variant_object(arg(1)));
                    if(source==bridge.objects.end()){
                        // 客體 IStream／ISequentialStream：以客體回呼讀完全部內容後再解析。
                        const auto self=arg(0),stream=variant_object(arg(1));
                        return nested_continuation(state,memory,"MSXML 串流載入",[this,service,self,stream](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                            // 參數須在任何客體回呼之前讀出：回呼會改寫暫存器與堆疊外的呼叫狀態。
                            const WindowsCall call(s,m,service);const auto success_at=call(2);const unsigned width=x86_?4U:8U;const auto size_bits=static_cast<std::uint8_t>(width*8);
                            m.store(GuestAddress{success_at},16,0);
                            std::vector<std::uint64_t> blocks;
                            struct Release {WindowsServices& self;GuestMemory& m;GuestState& s;std::vector<std::uint64_t>& blocks;~Release(){for(const auto block:blocks)(void)self.free_heap(m,block,s);}} cleanup{*this,m,s,blocks};
                            const auto scratch=[&](std::size_t size)->std::uint64_t{const auto block=allocate_heap(m,std::max<std::size_t>(size,1));if(!block)throw std::bad_alloc{};m.fill(GuestAddress{block},0,std::max<std::size_t>(size,1));blocks.push_back(block);return block;};
                            const auto com=[&](std::uint64_t object,unsigned index,std::vector<std::uint64_t> arguments)->service_callback::Task<std::uint64_t>{
                                const auto target=m.load(GuestAddress{m.load(GuestAddress{object},size_bits)+std::uint64_t{index}*width},size_bits);
                                arguments.insert(arguments.begin(),object);co_return co_await service_callback::call_value(target,std::move(arguments));};
                            std::uint32_t status=0;std::string bytes;bool complete=false;
                            try{
                                static constexpr std::array<std::uint8_t,16> iid_stream{0x0c,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46},iid_sequential{0x30,0x3a,0x73,0x0c,0x1c,0x2a,0xce,0x11,0xad,0xe5,0x00,0xaa,0x00,0x44,0x77,0x3d};
                                const auto cell=scratch(width);std::uint64_t reader=0;
                                for(const auto* iid:{&iid_stream,&iid_sequential}){const auto id=scratch(16);m.write(GuestAddress{id},std::span<const std::uint8_t>(*iid));m.store(GuestAddress{cell},size_bits,0);
                                    if(!(static_cast<std::uint32_t>(co_await com(stream,0,{id,cell}))&0x80000000U)){reader=m.load(GuestAddress{cell},size_bits);if(reader)break;}}
                                if(!reader)status=invalid;
                                else{
                                    constexpr std::uint32_t chunk=64*1024;const auto buffer=scratch(chunk),got=scratch(4);
                                    for(;;){m.store(GuestAddress{got},32,0);const auto hr=static_cast<std::uint32_t>(co_await com(reader,3,{buffer,chunk,got}));
                                        if(hr&0x80000000U){status=hr;break;}const auto count=std::min<std::uint64_t>(m.load(GuestAddress{got},32),chunk);
                                        if(bytes.size()+count>max_document_bytes){status=e_fail;break;}std::vector<std::uint8_t> piece(static_cast<std::size_t>(count));m.read(GuestAddress{buffer},std::span<std::uint8_t>(piece));bytes.append(piece.begin(),piece.end());
                                        if(!count || hr==1){complete=true;break;}}
                                    (void)co_await com(reader,2,{});
                                }
                            }catch(const MemoryFault&){status=invalid;}
                            if(complete){
                                try{auto& own=own_msxml(msxml_);const auto target=own.objects.find(self);require(target!=own.objects.end() && target->second.kind==Kind::Document);
                                    const bool ok=parse_document(target->second,bytes,{},nullptr);status=ok?0U:1U;if(ok && success_at)m.store(GuestAddress{success_at},16,0xffff);
                                }catch(const XmlError& error){status=error.code;}catch(const std::bad_alloc&){status=out_of_memory;}
                            }
                            call.return_to(s,status);co_return std::optional<std::uint32_t>{};
                        });
                    }
                    require(source->second.kind==Kind::Document);data=serialize(source->second.tree->doc);
                }else{
                    url=variant_text(arg(1));auto path=url;if(path.starts_with("file:///")){path.erase(0,8);std::replace(path.begin(),path.end(),'/','\\');}
                    const auto file=filesystem_.open_reader(path);require(!file.error,0x80070000U|file.error);const auto info=file.file->information();require(!info.error && info.metadata.size<=max_document_bytes);
                    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(info.metadata.size));const auto read=file.file->read(bytes,0);require(!read.error && read.bytes==bytes.size(),e_fail);data.assign(bytes.begin(),bytes.end());
                }
                o.url=url;if(parse_document(o,data,url,encoding))memory.store(GuestAddress{arg(2)},16,0xffff);else result=1;
            }else if(name=="get_parseError"){require(o.kind==Kind::Document);output(arg(1),error_object(o.failure));}
            else if(name=="get_schemas"){
                require(o.kind==Kind::Document);if(o.schemas)variant_out(arg(1),9,schemas_object(o.schemas));else{variant_out(arg(1),1,0);result=1;}
            }else if(name=="putref_schemas"){
                require(o.kind==Kind::Document);const auto type=variant_type(arg(1))&0xbfffU;
                if(type==0 || type==1)o.schemas.reset();
                else{const auto source=bridge.objects.find(variant_object(arg(1)));require(source!=bridge.objects.end() && source->second.kind==Kind::Schemas);
                    // 綱要快取版本須與文件相同（MSXML 不混用 4.0／6.0 的綱要物件）。
                    require(source->second.schemas->version==o.version);o.schemas=source->second.schemas;}
            }else if(name=="get_namespaces"){
                require(o.kind==Kind::Document);auto set=std::make_shared<SchemaSet>();set->version=o.version;std::set<std::string> seen;
                const auto note=[&](const std::string& uri){if(seen.insert(uri).second){SchemaEntry entry;entry.ns=uri;set->entries.push_back(std::move(entry));}};
                if(o.schemas)for(const auto& entry:o.schemas->entries)note(entry.ns);
                std::function<void(xmlNodePtr)> scan=[&](xmlNodePtr n){for(;n;n=n->next){if(n->type==XML_ELEMENT_NODE){if(n->ns)note(href(n));for(auto a=n->properties;a;a=a->next)if(a->ns)note(href(reinterpret_cast<xmlNodePtr>(a)));}scan(n->children);}};
                scan(o.tree->doc->children);MsxmlState::Object collection;collection.kind=Kind::Schemas;collection.version=o.version;collection.schemas=std::move(set);output(arg(1),create(std::move(collection)));
            }else if(name=="validate" || name=="validateNode"){
                require(o.kind==Kind::Document);const bool single=name=="validateNode";const auto out=arg(single?2:1);if(out)output(out,0);
                xmlNodePtr target=reinterpret_cast<xmlNodePtr>(o.tree->doc);
                if(single){const auto chosen=bridge.objects.find(arg(1));require(chosen!=bridge.objects.end() && chosen->second.node && chosen->second.tree==o.tree);target=chosen->second.node;
                    require(target->type==XML_ELEMENT_NODE || target->type==XML_DOCUMENT_NODE,e_fail);}
                ParseFailure failure;failure.url=o.url;
                if(!o.schemas || o.schemas->entries.empty())fail(failure,"Validate failed because the root element had no associated DTD/schema.");
                else (void)validate_with(*o.schemas,o.tree->doc,target,failure);
                if(failure.code)result=1;if(out)output(out,error_object(failure));
            }else if(name=="setProperty" || name=="getProperty"){
                require(o.kind==Kind::Document);const auto key=text(arg(1));const bool set=name=="setProperty";
                static const std::map<std::string,std::int64_t,std::less<>> flags{{"ServerHTTPRequest",0},{"NewParser",0},{"AllowDocumentFunction",0},{"AllowXsltScript",0},{"ForcedResync",1},{"MultipleErrorMessages",0},
                    {"MaxElementDepth",0},{"MaxXMLSize",0},{"UseInlineSchema",0},{"NormalizeAttributeValues",0},{"PopulateElementDefaultValues",0}};
                if(key=="SelectionLanguage"){
                    if(set){const auto value=variant_text(arg(2));require(value=="XPath" || (value=="XSLPattern" && o.version<6),e_fail);o.selection_language=value;}else variant_bstr(arg(2),o.selection_language);
                }else if(key=="SelectionNamespaces"){if(set)o.tree->selection_namespaces=variant_text(arg(2));else variant_bstr(arg(2),o.tree->selection_namespaces);}
                else if(key=="ProhibitDTD" || key=="ResolveExternals" || key=="ValidateOnParse"){
                    bool& field=key=="ProhibitDTD"?o.prohibit_dtd:key=="ResolveExternals"?o.externals:o.validate;
                    if(set)field=variant_int(arg(2))!=0;else variant_out(arg(2),11,field?0xffff:0);
                }else if(const auto flag=flags.find(key);flag!=flags.end()){
                    const bool integer=key=="MaxElementDepth" || key=="MaxXMLSize";
                    if(set){const auto value=variant_int(arg(2));require(!integer || value>=0);o.properties[key]=integer?value:(value!=0);}
                    else{auto value=flag->second;if(key=="MaxElementDepth" && o.version>=6)value=256;if(key=="NewParser" && o.version>=6)value=1;if(const auto stored=o.properties.find(key);stored!=o.properties.end())value=stored->second;
                        if(integer)variant_out(arg(2),3,static_cast<std::uint32_t>(value));else variant_out(arg(2),11,value?0xffff:0);}
                }else throw XmlError{invalid};
            }else if(name=="importNode"){
                require(o.kind==Kind::Document);output(arg(3),0);const auto source=bridge.objects.find(arg(1));require(source!=bridge.objects.end() && source->second.node);
                const auto from=source->second.node;require(from->type!=XML_DOCUMENT_NODE,e_fail);
                auto copy=xmlDocCopyNode(from,o.tree->doc,static_cast<std::uint16_t>(arg(2))?1:2);require(copy,out_of_memory);o.tree->detached.insert(copy);output(arg(3),node_object(o.tree,copy));
            }else if(name=="createNode" || name=="createElement" || name=="createTextNode" || name=="createComment" || name=="createCDATASection" || name=="createDocumentFragment" || name=="createAttribute"){
                require(o.kind==Kind::Document);unsigned type=1;std::string value;std::uint64_t out=arg(2);std::string ns;
                if(name=="createNode"){require(variant_type(arg(1))==3);type=static_cast<unsigned>(variant_value(arg(1)));value=text(arg(2));ns=text(arg(3));out=arg(4);}
                else if(name=="createDocumentFragment"){type=11;out=arg(1);}else{value=text(arg(1));type=name=="createElement"?1U:name=="createTextNode"?3U:name=="createComment"?8U:name=="createAttribute"?2U:4U;}
                output(out,0);xmlNodePtr made=nullptr;
                if(type==1){require(!value.empty() && !xmlValidateQName(BAD_CAST value.c_str(),0));auto colon=value.find(':');auto local=colon==value.npos?value:value.substr(colon+1);made=xmlNewDocNode(o.tree->doc,nullptr,BAD_CAST local.c_str(),nullptr);
                    if(made && !ns.empty()){auto prefix=colon==value.npos?std::string{}:value.substr(0,colon);auto binding=xmlNewNs(made,BAD_CAST ns.c_str(),prefix.empty()?nullptr:BAD_CAST prefix.c_str());xmlSetNs(made,binding);}}
                else if(type==2){require(!value.empty() && !xmlValidateQName(BAD_CAST value.c_str(),0));require(ns.empty(),e_notimpl);made=reinterpret_cast<xmlNodePtr>(xmlNewDocProp(o.tree->doc,BAD_CAST value.c_str(),nullptr));}
                else if(type==3)made=xmlNewDocText(o.tree->doc,BAD_CAST (name=="createNode"?"":value.c_str()));
                else if(type==4)made=xmlNewCDataBlock(o.tree->doc,BAD_CAST value.c_str(),static_cast<int>(value.size()));
                else if(type==8)made=xmlNewDocComment(o.tree->doc,BAD_CAST value.c_str());
                else if(type==11)made=xmlNewDocFragment(o.tree->doc);else throw XmlError{e_notimpl};
                require(made,out_of_memory);o.tree->detached.insert(made);output(out,node_object(o.tree,made));
            }else if(name=="put_text" || name=="put_nodeValue" || name=="put_nodeTypedValue" || name=="put_value"){
                require(node->type!=XML_DOCUMENT_NODE && (name!="put_nodeValue" || node->type!=XML_ELEMENT_NODE),0x80004005U);
                set_text(o,node,name=="put_text"?text(arg(1)):variant_text(arg(1)));
            }else if(name=="appendChild" || name=="removeChild" || name=="replaceChild" || name=="insertBefore" || name=="put_documentElement"){
                require(node->type==XML_ELEMENT_NODE || node->type==XML_DOCUMENT_NODE || node->type==XML_DOCUMENT_FRAG_NODE);
                const auto child_it=bridge.objects.find(arg(1));require(child_it!=bridge.objects.end() && child_it->second.node && child_it->second.tree==o.tree);
                auto child=child_it->second.node;require(child->type!=XML_DOCUMENT_NODE && child->type!=XML_ATTRIBUTE_NODE);for(auto ancestor=node;ancestor;ancestor=ancestor->parent)require(ancestor!=child,0x80004005U);
                xmlNodePtr before=nullptr,old=nullptr;std::uint64_t out=0;
                if(name=="removeChild"){require(child->parent==node);old=child;out=arg(2);}
                else if(name=="replaceChild"){const auto other=bridge.objects.find(arg(2));require(other!=bridge.objects.end());old=other->second.node;require(old && old->parent==node);before=old;out=arg(3);}
                else if(name=="insertBefore"){const auto type=variant_type(arg(2))&0xbfffU;if(type==9 || type==13){const auto other=bridge.objects.find(variant_value(arg(2)));require(other!=bridge.objects.end());before=other->second.node;require(before && before->parent==node);}else require(type==0 || type==1);out=arg(3);}
                else if(name=="appendChild")out=arg(2);
                else {require(o.kind==Kind::Document && child->type==XML_ELEMENT_NODE);old=xmlDocGetRootElement(o.tree->doc);before=old;}
                if(out)output(out,0);
                if(name!="removeChild" && child!=before){
                    if(node->type==XML_DOCUMENT_NODE && child->type==XML_ELEMENT_NODE){auto root=xmlDocGetRootElement(o.tree->doc);require(!root || root==old || root==child,0x80004005U);}
                    xmlUnlinkNode(child);o.tree->detached.erase(child);
                    // 避免 xmlAddChild 自動合併文字節點而銷毀已暴露的 COM 物件。
                    child->parent=node;child->next=before;child->prev=before?before->prev:node->last;
                    if(child->prev)child->prev->next=child;else node->children=child;
                    if(before)before->prev=child;else node->last=child;
                }
                if(old && old!=child){xmlUnlinkNode(old);o.tree->detached.insert(old);}else if(name=="removeChild"){xmlUnlinkNode(child);o.tree->detached.insert(child);}
                if(out)output(out,node_object(o.tree,old?old:child));
            }else if(name=="cloneNode"){
                auto copy=xmlDocCopyNode(node,o.tree->doc,arg(1)?1:2);require(copy,out_of_memory);o.tree->detached.insert(copy);output(arg(2),node_object(o.tree,copy));
            }else if(name=="getAttribute" || name=="setAttribute" || name=="removeAttribute"){
                require(node->type==XML_ELEMENT_NODE);const auto key=text(arg(1));require(!xmlValidateQName(BAD_CAST key.c_str(),0));
                if(name=="getAttribute"){require(arg(2),pointer_error);memory.write(GuestAddress{arg(2)},std::vector<std::uint8_t>(variant_size));const auto attribute=attribute_by_name(node,key);memory.store(GuestAddress{arg(2)},16,attribute?8:1);if(attribute)bstr(arg(2)+8,content(attribute));else result=1;}
                else if(name=="setAttribute"){const auto value=variant_text(arg(2));if(const auto attribute=attribute_by_name(node,key))set_text(o,attribute,value);
                    else require(xmlSetProp(node,BAD_CAST key.c_str(),BAD_CAST value.c_str()),out_of_memory);}
                else if(const auto attribute=attribute_by_name(node,key))detach(o,attribute);else result=1;
            }else if(name=="getAttributeNode" || name=="setAttributeNode" || name=="removeAttributeNode"){
                require(node->type==XML_ELEMENT_NODE);output(arg(2),0);
                if(name=="getAttributeNode"){const auto attribute=attribute_by_name(node,text(arg(1)));output(arg(2),node_object(o.tree,attribute));if(!attribute)result=1;}
                else if(name=="setAttributeNode"){const auto old=attach_attribute(o,node,detached_attribute(o,arg(1)));output(arg(2),node_object(o.tree,old));if(!old)result=1;}
                else{const auto chosen=bridge.objects.find(arg(1));require(chosen!=bridge.objects.end() && chosen->second.kind==Kind::Attribute && chosen->second.node->parent==node);
                    detach(o,chosen->second.node);output(arg(2),node_object(o.tree,chosen->second.node));}
            }else if(name=="get_attributes"){
                if(node->type!=XML_ELEMENT_NODE){output(arg(1),0);result=1;}
                else{MsxmlState::Object map;map.kind=Kind::Map;map.tree=o.tree;map.list_root=node;output(arg(1),create(std::move(map)));}
            }else if(name=="get_nodeName" || name=="get_tagName" || name=="get_name")bstr(arg(1),node_name(node));
            else if(name=="get_nodeType")output32(arg(1),node->type);
            else if(name=="get_text")bstr(arg(1),content(node));
            else if(name=="get_value")variant_bstr(arg(1),content(node));
            else if(name=="get_nodeValue" || name=="get_nodeTypedValue" || name=="get_dataType"){
                require(arg(1),pointer_error);memory.write(GuestAddress{arg(1)},std::vector<std::uint8_t>(variant_size));
                const bool null=name=="get_dataType" || node->type==XML_DOCUMENT_NODE || node->type==XML_DOCUMENT_FRAG_NODE || (name=="get_nodeValue" && node->type==XML_ELEMENT_NODE);
                memory.store(GuestAddress{arg(1)},16,null?1:8);if(!null)bstr(arg(1)+8,content(node));else if(name!="get_nodeTypedValue")result=1;
            }else if(name=="get_firstChild" || name=="get_lastChild" || name=="get_parentNode" || name=="get_previousSibling" || name=="get_nextSibling" || name=="get_ownerDocument" || name=="get_documentElement" || name=="get_doctype"){
                // 屬性節點在 DOM 中沒有父節點與兄弟節點。
                const bool attribute=node->type==XML_ATTRIBUTE_NODE;
                const auto target=name=="get_firstChild"?node->children:name=="get_lastChild"?node->last:attribute && (name=="get_parentNode" || name=="get_previousSibling" || name=="get_nextSibling")?nullptr:
                    name=="get_parentNode"?node->parent:name=="get_previousSibling"?node->prev:name=="get_nextSibling"?node->next:name=="get_ownerDocument"?(o.kind==Kind::Document?nullptr:reinterpret_cast<xmlNodePtr>(o.tree->doc)):name=="get_doctype"?reinterpret_cast<xmlNodePtr>(o.tree->doc->intSubset):xmlDocGetRootElement(o.tree->doc);
                output(arg(1),node_object(o.tree,target));if(!target)result=1;
            }else if(name=="get_childNodes" || name=="getElementsByTagName" || name=="selectNodes" || name=="selectSingleNode"){
                MsxmlState::Object list;list.kind=Kind::List;list.tree=o.tree;list.list_root=node;list.descendants=name=="getElementsByTagName";
                if(list.descendants)list.tag=text(arg(1));
                if(name.starts_with("select")){
                    list.xpath=true;auto context=xmlXPathNewContext(o.tree->doc);require(context,out_of_memory);context->node=node;
                    // SelectionNamespaces："xmlns:a='uri' xmlns:b=\"uri\"" 登錄為 XPath 前綴。
                    const auto& declared=o.tree->selection_namespaces;for(std::size_t at=declared.find("xmlns:");at!=std::string::npos;at=declared.find("xmlns:",at)){
                        at+=6;const auto equal=declared.find('=',at);if(equal==std::string::npos)break;const auto prefix=declared.substr(at,equal-at);if(equal+1>=declared.size())break;
                        const auto quote=declared[equal+1];const auto close=declared.find(quote,equal+2);if((quote!='\'' && quote!='"') || close==std::string::npos)break;
                        const auto uri=declared.substr(equal+2,close-equal-2);(void)xmlXPathRegisterNs(context,BAD_CAST prefix.c_str(),BAD_CAST uri.c_str());at=close;}
                    const auto query=text(arg(1));auto selected=xmlXPathEvalExpression(BAD_CAST query.c_str(),context);
                    if(selected && selected->type==XPATH_NODESET && selected->nodesetval)for(int i=0;i<selected->nodesetval->nodeNr;++i)if(selected->nodesetval->nodeTab[i]->type!=XML_NAMESPACE_DECL)list.selected.push_back(selected->nodesetval->nodeTab[i]);
                    const bool valid=selected && selected->type==XPATH_NODESET;xmlXPathFreeObject(selected);xmlXPathFreeContext(context);require(valid,0x80004005U);
                }
                if(name=="selectSingleNode"){output(arg(2),list.selected.empty()?0:node_object(o.tree,list.selected.front()));if(list.selected.empty())result=1;}else output(arg(name=="get_childNodes"?1:2),create(std::move(list)));
            }else if(name=="hasChildNodes" || name=="get_parsed" || name=="get_specified"){
                require(arg(1),pointer_error);memory.store(GuestAddress{arg(1)},16,(name=="hasChildNodes"?!node->children:false)?0:0xffff);
            }else if(name=="get_readyState")output32(arg(1),4);
            else if(name=="get_url")bstr(arg(1),o.url);
            else if(name=="get_namespaceURI" || name=="get_prefix" || name=="get_baseName"){
                const xmlChar* value=name=="get_baseName"?node->name:node->ns?(name=="get_prefix"?node->ns->prefix:node->ns->href):nullptr;
                if(name=="get_baseName" && node->type!=XML_ELEMENT_NODE && node->type!=XML_ATTRIBUTE_NODE)value=nullptr;bstr(arg(1),value?reinterpret_cast<const char*>(value):"");
            }else if(name=="get_async" || name=="get_validateOnParse" || name=="get_resolveExternals" || name=="get_preserveWhiteSpace" || name=="put_async" || name=="put_validateOnParse" || name=="put_resolveExternals" || name=="put_preserveWhiteSpace"){
                // resolveExternals 只記錄設定：外部實體與 DTD 一律不經宿主檔案系統載入（XML_PARSE_NONET、不啟用 DTDLOAD）。
                bool& field=name.ends_with("async")?o.async:name.ends_with("validateOnParse")?o.validate:name.ends_with("resolveExternals")?o.externals:o.preserve;
                if(name.starts_with("put_"))field=static_cast<std::uint16_t>(arg(1))!=0;else{require(arg(1),pointer_error);memory.store(GuestAddress{arg(1)},16,field?0xffff:0);}
            }else if(name=="get_xml" || name=="save"){
                const auto buffer=xmlBufferCreate();require(buffer,out_of_memory);xmlNodeDump(buffer,o.tree->doc,node,0,0);std::string xml(reinterpret_cast<const char*>(xmlBufferContent(buffer)),static_cast<std::size_t>(xmlBufferLength(buffer)));xmlBufferFree(buffer);
                if(node->type==XML_ATTRIBUTE_NODE && !xml.empty() && xml.front()==' ')xml.erase(0,1);
                if(name=="get_xml")bstr(arg(1),xml);else{const auto path=variant_text(arg(1));const auto file=filesystem_.open_host(path,0x40000000U,2,0x80,1);require(!file.error,0x80070000U|file.error);const auto io=file.file->write(std::span(reinterpret_cast<const std::uint8_t*>(xml.data()),xml.size()),0);require(!io.error && io.bytes==xml.size(),0x80004005U);}
            }else throw HostCallFault("尚未實作 MSXML DOM 方法："+std::string(name));
        }
    }catch(const XmlError& error){result=error.code;}catch(const std::bad_alloc&){result=out_of_memory;}
    arg.return_to(state,result);return std::nullopt;
}
}
