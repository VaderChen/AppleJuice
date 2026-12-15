// xpsprint.dll：StartXpsPrintJob（IXpsPrintJob／IXpsPrintJobStream）與 StartXpsPrintJob1（IXpsOMPackageTarget／IXpsOMPackageWriter）。
// - 只有虛擬印表機「Win64 PDF」（列印子系統可用時；名稱不分大小寫）。內容以軟體繪製（xps_render）成點陣頁面並寫成 PDF：
//   有 outputFileName 時寫到該檔，否則同 GDI 列印寫到 C:\x64arm-print-<pid>-<工作>.pdf。
// - StartXpsPrintJob：文件串流收到的 XPS／OpenXPS 套件在兩個串流（文件，以及有交出時的列印票證）都 Close 之後解析輸出。
//   IXpsPrintJobStream::Read 不支援（E_NOTIMPL）。串流未 Close 就放開最後一個參考時，工作視為取消。
// - StartXpsPrintJob1：IXpsOMPackageWriter::AddPage 以客體的 IXpsOMPage::Write 取得頁面標記，並經頁面所屬
//   IXpsOMPageReference::CollectPartResources 與 AddResource 取得字型、影像與色彩設定檔的內容；Close 後輸出。
//   遠端資源字典（IXpsOMRemoteDictionaryResource）沒有序列化介面可取得，不支援；文件結構、簽章區塊、縮圖與頁面列印票證忽略。
// - 解析度預設 150 dpi；整份文件的像素總量超過上限或 PDF 超過 64 MiB 時自動降低（最低 24 dpi），頁面實體大小不變。
// - 列印票證（文件串流的列印票證，或 CreateXpsOMPackageWriter 的文件序列列印票證）只取份數（JobCopiesAllDocuments、
//   DocumentCopiesAllPages）與自動分頁（JobCollateAllDocuments、DocumentCollate）；套件內的列印票證部分不套用。
// - 每繪製完一頁設定進度事件，結束（完成、失敗或取消）時設定完成事件。printablePagesOn 不支援（必須為 NULL 且數量 0）。
#include "x64arm/windows_services.hpp"
#include "x64arm/native_pdf.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/windows_runtime.hpp"
#include "service_callback_task.hpp"
#include "xps_package.hpp"
#include "xps_render.hpp"
#include <libxml/parser.h>
#include <libxml/tree.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <new>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <unistd.h>
#include <vector>

namespace x64arm {
namespace {
using Bytes=std::vector<std::uint8_t>;
using Guid=std::array<std::uint8_t,16>;
using Task=service_callback::Task<std::uint64_t>;
struct Failure {std::uint32_t code;};
[[noreturn]] void fail(std::uint32_t code){throw Failure{code};}
void need(bool ok,std::uint32_t code){if(!ok)fail(code);}
bool failed(std::uint64_t hr){return (hr&0x80000000ULL)!=0;}

constexpr std::uint32_t e_invalidarg=0x80070057U,e_outofmemory=0x8007000EU,e_pointer=0x80004003U,e_nointerface=0x80004002U,
    e_notimpl=0x80004001U,e_unexpected=0x8000FFFFU,e_fail=0x80004005U;
constexpr std::uint32_t invalid_printer_name=0x80070709U,cancelled=0x800704C7U,stg_invalidpointer=0x80030009U,stg_mediumfull=0x80030070U,
    write_fault=0x8007001DU;
constexpr std::uint32_t xps_missing_document=0x80520109U,xps_missing_page_in_document=0x8052010CU,xps_writer_not_closed=0x8052050CU;
// XPS_JOB_COMPLETION
constexpr std::uint32_t in_progress=0,completed=1,job_cancelled=2,failed_completion=3;
constexpr Guid iid_unknown{0,0,0,0,0,0,0,0,0xC0,0,0,0,0,0,0,0x46};
constexpr Guid iid_sequential_stream{0x30,0x3a,0x73,0x0c,0x1c,0x2a,0xce,0x11,0xad,0xe5,0x00,0xaa,0x00,0x44,0x77,0x3d};
constexpr Guid iid_print_job{0x06,0x9b,0xb8,0x5a,0x94,0x81,0x5f,0x42,0xab,0x3b,0xd7,0xa9,0x6e,0x35,0x01,0x61};
constexpr Guid iid_print_job_stream{0x5f,0xdc,0x77,0x7a,0xd6,0x45,0xff,0x4d,0x93,0x07,0xd8,0xcb,0x84,0x63,0x47,0xca};
constexpr Guid iid_package_target{0xb0,0x9d,0x9a,0x21,0x59,0x49,0xd0,0x47,0x80,0x34,0xb1,0xce,0x84,0xf4,0x1a,0x4d};
constexpr Guid iid_package_writer{0x82,0xa1,0x2a,0x4e,0x43,0xa4,0xc6,0x42,0xb4,0x1b,0x4f,0x8e,0x9d,0xe7,0x3f,0xf9};
constexpr Guid iid_font_resource{0x08,0x57,0xc4,0xa8,0xd9,0x47,0xf4,0x4a,0x8d,0x20,0x33,0xb4,0x8c,0x9b,0x84,0x85};
constexpr Guid iid_image_resource{0x7d,0x41,0xb8,0x3d,0x50,0xae,0x5e,0x48,0x9a,0x44,0xd7,0x75,0x8f,0x78,0xa2,0x3f};
constexpr Guid iid_color_profile_resource{0x69,0x7d,0xbd,0x67,0xef,0x1e,0xb1,0x4b,0xb5,0xe7,0x6f,0x4f,0x87,0xbe,0x8a,0xbe};
// 客體介面的 vtable 索引（mingw xpsobjectmodel.h／msopc.h／objidl.h 的順序）。
constexpr unsigned part_get_name=3,resource_get_stream=5,page_get_owner=5,page_get_dimensions=7,page_write=24,
    reference_collect_resources=17,collection_get_count=3,collection_get_at=4,uri_get_path=15,uri_get_raw=18,
    stream_read=3,stream_seek=5;

struct Job {
    std::uint32_t id{};std::string output;std::u16string title;
    std::uint64_t progress_event{},completion_event{};
    Bytes document,ticket;
    bool document_closed{},ticket_handed{},ticket_closed{},finished{};
    // StartXpsPrintJob1：物件模型的頁面與資源。
    std::vector<xps::Part> parts;std::set<std::string> part_keys;std::vector<xps::PageReference> pages;
    unsigned documents{};bool writer_created{},writer_closed{};
    // XPS_JOB_STATUS
    std::int32_t current_document{},current_page{},current_page_total{};
    std::uint32_t completion{in_progress},status{};
};
enum class Kind:std::uint8_t {Job,Document,Ticket,Sink,Target,Writer};
struct Object {Kind kind{};std::uint32_t refs{1};std::shared_ptr<Job> job;bool closed{};std::shared_ptr<Bytes> sink;};

// 列印票證中的份數與自動分頁（找不到時為預設值）。
struct TicketSettings {
    unsigned job_copies{1},document_copies{1};bool collate{};
    unsigned copies() const {return std::min(job_copies*document_copies,99U);} // 工作份數×文件份數
};
std::string local_name(const xmlChar* name){
    const std::string text=name?reinterpret_cast<const char*>(name):"";
    const auto colon=text.rfind(':');return colon==std::string::npos?text:text.substr(colon+1);
}
std::string attribute(xmlNode* node,const char* name){
    xmlChar* value=xmlGetProp(node,reinterpret_cast<const xmlChar*>(name));
    std::string out=value?reinterpret_cast<const char*>(value):"";
    if(value)xmlFree(value);
    return out;
}
std::string text_of(xmlNode* node){
    xmlChar* value=xmlNodeGetContent(node);
    std::string out=value?reinterpret_cast<const char*>(value):"";
    if(value)xmlFree(value);
    return out;
}
void read_ticket(xmlNode* node,TicketSettings& s,unsigned depth){
    for(auto* n=node;n && depth<64;n=n->next){
        if(n->type!=XML_ELEMENT_NODE)continue;
        const auto element=local_name(n->name);
        const auto name=local_name(reinterpret_cast<const xmlChar*>(attribute(n,"name").c_str()));
        if(element=="ParameterInit" && (name=="JobCopiesAllDocuments" || name=="DocumentCopiesAllPages")){
            for(auto* v=n->children;v;v=v->next)if(v->type==XML_ELEMENT_NODE && local_name(v->name)=="Value"){
                const auto text=text_of(v);char* end=nullptr;const long value=std::strtol(text.c_str(),&end,10);
                if(end && end!=text.c_str() && value>=1){
                    const auto copies=static_cast<unsigned>(std::min<long>(value,99));
                    (name=="JobCopiesAllDocuments"?s.job_copies:s.document_copies)=copies;
                }
            }
            continue;
        }
        if(element=="Feature" && (name=="JobCollateAllDocuments" || name=="DocumentCollate")){
            for(auto* o=n->children;o;o=o->next)if(o->type==XML_ELEMENT_NODE && local_name(o->name)=="Option")
                s.collate=local_name(reinterpret_cast<const xmlChar*>(attribute(o,"name").c_str()))=="Collated";
            continue;
        }
        read_ticket(n->children,s,depth+1);
    }
}
TicketSettings ticket_settings(const Bytes& ticket){
    TicketSettings s;
    if(ticket.empty() || ticket.size()>(16U<<20))return s;
    xmlDoc* doc=xmlReadMemory(reinterpret_cast<const char*>(ticket.data()),static_cast<int>(ticket.size()),nullptr,nullptr,XML_PARSE_NONET|XML_PARSE_NOERROR|XML_PARSE_NOWARNING);
    if(!doc)return s;
    if(!doc->intSubset)read_ticket(xmlDocGetRootElement(doc),s,0); // 不接受 DOCTYPE
    xmlFreeDoc(doc);
    return s;
}
bool same_printer(std::u16string_view name){
    constexpr std::u16string_view printer=u"Win64 PDF";
    if(name.size()!=printer.size())return false;
    for(std::size_t i=0;i<name.size();++i){
        auto a=name[i],b=printer[i];
        if(a>=u'a' && a<=u'z')a=static_cast<char16_t>(a-32);
        if(b>=u'a' && b<=u'z')b=static_cast<char16_t>(b-32);
        if(a!=b)return false;
    }
    return true;
}
std::string_view family_of(Kind k){
    switch(k){
    case Kind::Job:return "internal-xpsprint-job";
    case Kind::Target:return "internal-xpsprint-target";
    case Kind::Writer:return "internal-xpsprint-writer";
    default:return "internal-xpsprint-stream";
    }
}
service_callback::BasicCall<std::uint64_t> guest_call(std::uint64_t target,std::vector<std::uint64_t> args){
    GuestCallback spec{};spec.target=target;spec.arguments=std::move(args);
    return service_callback::call_native(std::move(spec));
}
}

struct XpsPrintState {std::map<std::uint64_t,Object> objects;std::map<std::string,std::uint64_t,std::less<>> vtables;};

std::span<const WindowsServiceDescriptor> xpsprint_service_descriptors(){
    static constexpr WindowsServiceDescriptor rows[]{
        // StartXpsPrintJob(printerName, jobName, outputFileName, progressEvent, completionEvent, printablePagesOn,
        //                  printablePagesOnCount, xpsPrintJob, documentStream, printTicketStream)
        {"xpsprint.dll","StartXpsPrintJob",10,0,0,0x40},
        // StartXpsPrintJob1(printerName, jobName, outputFileName, progressEvent, completionEvent, xpsPrintJob, printContentReceiver)
        {"xpsprint.dll","StartXpsPrintJob1",7},
        // IXpsPrintJob
        {"internal-xpsprint-job","QueryInterface",3},{"internal-xpsprint-job","AddRef",1},{"internal-xpsprint-job","Release",1},
        {"internal-xpsprint-job","Cancel",1},{"internal-xpsprint-job","GetJobStatus",2},
        // IXpsPrintJobStream（ISequentialStream＋Close；也用於接收 IXpsOMPage::Write 的輸出）
        {"internal-xpsprint-stream","QueryInterface",3},{"internal-xpsprint-stream","AddRef",1},{"internal-xpsprint-stream","Release",1},
        {"internal-xpsprint-stream","Read",4,0,0,0x4},{"internal-xpsprint-stream","Write",4,0,0,0x4},{"internal-xpsprint-stream","Close",1},
        // IXpsOMPackageTarget
        {"internal-xpsprint-target","QueryInterface",3},{"internal-xpsprint-target","AddRef",1},{"internal-xpsprint-target","Release",1},
        {"internal-xpsprint-target","CreateXpsOMPackageWriter",5},
        // IXpsOMPackageWriter
        {"internal-xpsprint-writer","QueryInterface",3},{"internal-xpsprint-writer","AddRef",1},{"internal-xpsprint-writer","Release",1},
        {"internal-xpsprint-writer","StartNewDocument",6},{"internal-xpsprint-writer","AddPage",7},{"internal-xpsprint-writer","AddResource",2},
        {"internal-xpsprint-writer","Close",1},{"internal-xpsprint-writer","IsClosed",2},
    };
    return rows;
}

std::optional<std::uint32_t> WindowsServices::invoke_xpsprint(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(!xpsprint_)xpsprint_=std::make_shared<XpsPrintState>();
    return nested_continuation(state,memory,service.symbol,[this,service](GuestState& gs,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
    const WindowsCall call(gs,m,service);
    const std::string_view family=service.family,name=service.symbol;
    std::vector<std::uint64_t> a;for(unsigned i=0;i<service.arguments;++i)a.push_back(call(i));
    const auto arg=[&](unsigned i){return i<a.size()?a[i]:0;};
    const auto holder=xpsprint_;auto& s=*holder;
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const std::uint64_t mask=x86_?0xFFFFFFFFULL:~0ULL;
    const auto u32=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
    const auto store32=[&](std::uint64_t p,std::uint32_t v){m.store(GuestAddress{p},32,v);};
    const auto load32=[&](std::uint64_t p){return static_cast<std::uint32_t>(m.load(GuestAddress{p},32));};
    const auto put_pointer=[&](std::uint64_t p,std::uint64_t v){m.store(GuestAddress{p},bits,v);};
    const auto get_pointer=[&](std::uint64_t p){return m.load(GuestAddress{p},bits)&mask;};
    const auto writable=[&](std::uint64_t p,std::size_t n){need(p!=0,e_pointer);m.check(GuestAddress{p},n,Access::Write);};
    const auto read_guid=[&](std::uint64_t p){need(p!=0,e_invalidarg);Guid g{};m.read(GuestAddress{p},g);return g;};
    const auto vtable=[&](Kind kind)->std::uint64_t{
        const auto f=family_of(kind);
        if(const auto found=s.vtables.find(f);found!=s.vtables.end())return found->second;
        std::vector<std::string_view> methods;for(const auto& row:xpsprint_service_descriptors())if(row.family==f)methods.push_back(row.symbol);
        const auto table=runtime_allocate(m,Bytes(methods.size()*unit,0));need(table!=0,e_outofmemory);
        for(std::size_t i=0;i<methods.size();++i)m.store(GuestAddress{table+i*unit},bits,resolve(f,methods[i]).value);
        s.vtables.emplace(std::string(f),table);return table;
    };
    const auto create=[&](Object o)->std::uint64_t{
        const auto table=vtable(o.kind);need(s.objects.size()<65536,e_outofmemory);
        const auto block=allocate_heap(m,unit);need(block!=0,e_outofmemory);
        m.store(GuestAddress{block},bits,table);s.objects.emplace(block,std::move(o));return block;
    };
    // 宿主自己持有的參考（例如交給 IXpsOMPage::Write 的接收串流）放開。
    const auto host_release=[&](std::uint64_t block){
        const auto f=s.objects.find(block);if(f==s.objects.end())return;
        if(--f->second.refs==0){s.objects.erase(f);(void)free_heap(m,block,gs);}
    };
    const auto signal=[&](std::uint64_t event){if(event)(void)nested_service(gs,m,"kernel32.dll","SetEvent",{event&mask});};
    const auto finish=[&](Job& job,std::uint32_t completion,std::uint32_t status){
        if(job.finished)return;
        job.finished=true;job.completion=completion;job.status=status;
        job.document.clear();job.document.shrink_to_fit();job.ticket.clear();job.parts.clear();job.part_keys.clear();job.pages.clear();
        signal(job.completion_event);
    };
    // 逐頁繪製並寫成 PDF。
    const auto output=[&](Job& job,const xps::Package& package,const std::vector<xps::PageReference>& pages){
        try{
            if(pages.empty())fail(xps_missing_page_in_document);
            const auto settings=ticket_settings(job.ticket);
            // 解析度：整份文件約 256M 像素以內，最高 150 dpi。
            double area=0;
            for(const auto& p:pages)area+=(p.width>0?p.width:816)/96*((p.height>0?p.height:1056)/96);
            double dpi=std::clamp(std::sqrt(256.0*1024*1024/std::max(area,1.0)),24.0,150.0);
            Bytes pdf;
            for(unsigned attempt=0;;++attempt){
                std::vector<GuiBitmap> bitmaps;bitmaps.reserve(pages.size());
                // 各頁實體大小（點）：過大的頁面點陣解析度會低於 dpi，PDF 頁面大小仍依實體大小。
                std::vector<std::array<double,2>> points;points.reserve(pages.size());
                const auto cache=xps::make_render_cache();
                std::int32_t page_in_document=0;unsigned document=0;
                for(std::size_t i=0;i<pages.size();++i){
                    if(pages[i].document!=document){document=pages[i].document;page_in_document=0;}
                    std::array<double,2> size{};
                    bitmaps.push_back(xps::render_page(package,pages[i],dpi,*cache,&size));
                    points.push_back({size[0]*72/96,size[1]*72/96});
                    if(attempt==0){
                        job.current_document=static_cast<std::int32_t>(document);job.current_page=++page_in_document;
                        job.current_page_total=static_cast<std::int32_t>(i+1);signal(job.progress_event);
                    }
                }
                try{pdf=native_pdf_document(bitmaps,job.title,settings.copies(),settings.collate,dpi,points);break;}
                catch(const std::length_error&){
                    // 份數×頁數超過上限時降低解析度沒有幫助。
                    if(pages.size()*settings.copies()>1024 || attempt>=3 || dpi<=24)throw;
                    dpi=std::max(24.0,dpi*0.6);
                }
            }
            auto file=filesystem_.open_host(job.output,0x40000000,2,0,1);
            if(file.error)fail(0x80070000U|(file.error&0xFFFFU));
            std::size_t at=0;
            while(at<pdf.size()){
                const auto written=file.file->write(std::span(pdf).subspan(at),at);
                if(written.error || !written.bytes)fail(written.error?0x80070000U|(written.error&0xFFFFU):write_fault);
                at+=static_cast<std::size_t>(written.bytes);
            }
            if(const auto error=file.file->flush())fail(0x80070000U|(error&0xFFFFU));
            finish(job,completed,0);
        }
        catch(const Failure& f){finish(job,failed_completion,f.code);}
        catch(const xps::PackageError& e){finish(job,failed_completion,e.code);}
        catch(const std::bad_alloc&){finish(job,failed_completion,e_outofmemory);}
        catch(const std::length_error&){finish(job,failed_completion,e_outofmemory);}
        catch(const std::exception&){finish(job,failed_completion,e_fail);}
    };
    const auto print_stream_job=[&](Job& job){
        if(job.finished || !job.document_closed || (job.ticket_handed && !job.ticket_closed))return;
        try{
            const auto package=xps::Package::parse(job.document);
            output(job,package,xps::page_list(package));
        }
        catch(const xps::PackageError& e){finish(job,failed_completion,e.code);}
        catch(const std::bad_alloc&){finish(job,failed_completion,e_outofmemory);}
        catch(const std::exception&){finish(job,failed_completion,e_fail);}
    };
    // ---- 客體 COM 呼叫 ----
    // 協程輔助函式不往外丟例外（客體回呼本身的故障除外）：同步區段的錯誤轉成 HRESULT 回傳，
    // 讓呼叫端一定能放開已取得的客體介面（co_await 不可寫在 catch 內）。
    const auto code_of=[&](auto&& body)->std::uint32_t{
        try{body();return 0;}
        catch(const Failure& f){return f.code;}
        catch(const MemoryFault&){return e_pointer;}
        catch(const std::bad_alloc&){return e_outofmemory;}
        catch(const std::length_error&){return e_outofmemory;}
        catch(const std::invalid_argument&){return e_invalidarg;}
        catch(const std::exception&){return e_fail;}
    };
    // 客體暫存區：介面輸出槽、BSTR 槽、計數、IID 與頁面大小各一格，以及 1 MiB 讀取緩衝；整次呼叫共用，結束時釋放。
    constexpr std::uint32_t chunk=1U<<20;
    std::uint64_t slots=0,buffer=0;
    struct ScratchGuard {std::function<void()> release;~ScratchGuard(){release();}} guard{[&]{
        if(slots)(void)free_heap(m,slots,gs);
        if(buffer)(void)free_heap(m,buffer,gs);
    }};
    const auto slot_object=[&]{return slots;};const auto slot_bstr=[&]{return slots+8;};const auto slot_count=[&]{return slots+16;};
    const auto slot_iid=[&]{return slots+24;};const auto slot_size=[&]{return slots+40;};
    // 在取得任何客體介面之前配置（失敗時直接以例外結束呼叫）。
    const auto ensure_slots=[&]{if(!slots){slots=allocate_heap(m,48);need(slots!=0,e_outofmemory);m.fill(GuestAddress{slots},0,48);}};
    const auto com=[&](std::uint64_t object,unsigned index,std::vector<std::uint64_t> args)->Task{
        if(!object)co_return std::uint64_t{e_pointer};
        std::uint64_t fn=0;
        if(const auto error=code_of([&]{const auto table=get_pointer(object);fn=table?get_pointer(table+static_cast<std::uint64_t>(index)*unit):0;}))co_return std::uint64_t{error};
        if(!fn)co_return std::uint64_t{e_pointer};
        args.insert(args.begin(),object);
        co_return (co_await guest_call(fn,std::move(args)))&0xffffffffULL;
    };
    const auto release=[&](std::uint64_t object)->Task{if(!object)co_return std::uint64_t{0};co_return co_await com(object,2,{});};
    // 取得介面指標輸出（out 參數）的方法：結果放在 slot_object。
    const auto get_object=[&](std::uint64_t object,unsigned index,std::vector<std::uint64_t> before,std::uint64_t& out)->Task{
        out=0;
        if(const auto error=code_of([&]{put_pointer(slot_object(),0);}))co_return std::uint64_t{error};
        before.push_back(slot_object());
        const auto hr=co_await com(object,index,std::move(before));
        if(const auto error=code_of([&]{out=get_pointer(slot_object());}))co_return std::uint64_t{error};
        if(failed(hr) && out){(void)co_await release(out);out=0;}
        co_return hr;
    };
    // 部分名稱：IXpsOMPart::GetPartName → IOpcPartUri::GetPath（沒有時 GetRawUri）的 BSTR，轉成套件內名稱。
    std::string part_text;
    const auto part_name=[&](std::uint64_t part)->Task{
        part_text.clear();
        std::uint64_t uri=0;
        const auto hr=co_await get_object(part,part_get_name,{},uri);
        if(failed(hr) || !uri)co_return failed(hr)?hr:std::uint64_t{e_invalidarg};
        std::uint32_t error=0;
        for(const unsigned index:{uri_get_path,uri_get_raw}){
            if((error=code_of([&]{put_pointer(slot_bstr(),0);})))break;
            const auto got=co_await com(uri,index,{slot_bstr()});
            std::uint64_t bstr=0;
            if((error=code_of([&]{bstr=get_pointer(slot_bstr());})))break;
            if(bstr){
                if(!failed(got))error=code_of([&]{part_text=xps::part_name_from_uri(utf16_to_utf8(read_utf16(m,GuestAddress{bstr},32767)));});
                (void)nested_service(gs,m,"oleaut32.dll","SysFreeString",{bstr});
            }
            if(error || !part_text.empty())break;
        }
        (void)co_await release(uri);
        if(error){part_text.clear();co_return std::uint64_t{error};}
        co_return std::uint64_t{part_text.empty()?e_invalidarg:0U};
    };
    // 讀出 IStream 的全部內容（從頭開始）。
    Bytes stream_data;
    const auto read_stream=[&](std::uint64_t stream)->Task{
        stream_data.clear();
        if(!buffer){buffer=allocate_heap(m,chunk);if(!buffer)co_return std::uint64_t{e_outofmemory};}
        // Seek(LARGE_INTEGER 0, STREAM_SEEK_SET, NULL)：x86 的 LARGE_INTEGER 以兩個 32 位元引數傳遞。
        if(x86_)(void)co_await com(stream,stream_seek,{0,0,0,0});else (void)co_await com(stream,stream_seek,{0,0,0});
        for(;;){
            if(const auto error=code_of([&]{store32(slot_count(),0);}))co_return std::uint64_t{error};
            const auto hr=co_await com(stream,stream_read,{buffer,chunk,slot_count()});
            if(failed(hr))co_return hr;
            std::uint32_t got=0;
            const auto error=code_of([&]{
                got=std::min(load32(slot_count()),chunk);
                if(!got)return;
                need(stream_data.size()<=xps::part_limit-got,e_outofmemory);
                const auto at=stream_data.size();stream_data.resize(at+got);m.read(GuestAddress{buffer},std::span(stream_data).subspan(at));
            });
            if(error){stream_data.clear();co_return std::uint64_t{error};}
            if(!got || hr==1)break; // S_FALSE：已到結尾
        }
        co_return std::uint64_t{0};
    };
    // 資源（字型、影像、色彩設定檔）：部分名稱＋GetStream 的內容；同名部分只取第一次。
    const auto add_resource_part=[&](Job& job,std::uint64_t resource,std::string content_type)->Task{
        const auto hr=co_await part_name(resource);
        if(failed(hr))co_return hr;
        const auto part=part_text;
        std::string key;
        if(const auto error=code_of([&]{key=xps::part_key(part);}))co_return std::uint64_t{error};
        if(job.part_keys.count(key))co_return std::uint64_t{0};
        std::uint64_t stream=0;
        const auto got=co_await get_object(resource,resource_get_stream,{},stream);
        if(failed(got) || !stream)co_return failed(got)?got:std::uint64_t{e_unexpected};
        const auto read=co_await read_stream(stream);
        (void)co_await release(stream);
        if(failed(read))co_return read;
        if(job.finished)co_return std::uint64_t{0};
        co_return std::uint64_t{code_of([&]{
            need(job.parts.size()<xps::entry_limit,e_outofmemory);
            job.part_keys.insert(key);
            job.parts.push_back({part,std::move(stream_data),std::move(content_type)});
        })};
    };
    const auto query=[&](std::uint64_t object,const Guid& iid,std::uint64_t& out)->Task{
        out=0;
        if(const auto error=code_of([&]{m.write(GuestAddress{slot_iid()},iid);}))co_return std::uint64_t{error};
        co_return co_await get_object(object,0,{slot_iid()},out);
    };
    // 資源依介面種類加入；其他資源（遠端字典、文件結構等）不參與繪製。
    const auto add_any_resource=[&](Job& job,std::uint64_t resource)->Task{
        struct Type {const Guid* iid;const char* content_type;};
        static constexpr Type types[]{{&iid_font_resource,"application/vnd.ms-opentype"},{&iid_image_resource,""},
            {&iid_color_profile_resource,"application/vnd.ms-color.iccprofile"}};
        for(const auto& t:types){
            std::uint64_t typed=0;
            const auto hr=co_await query(resource,*t.iid,typed);
            if(failed(hr) || !typed)continue;
            const auto added=co_await add_resource_part(job,typed,t.content_type);
            (void)co_await release(typed);
            co_return added;
        }
        co_return std::uint64_t{0};
    };
    // 列印票證資源（文件序列層級）讀成工作的列印票證。
    const auto read_ticket_resource=[&](Job& job,std::uint64_t ticket)->Task{
        if(!ticket)co_return std::uint64_t{0};
        std::uint64_t stream=0;
        const auto got=co_await get_object(ticket,resource_get_stream,{},stream);
        if(failed(got) || !stream)co_return got;
        const auto read=co_await read_stream(stream);
        (void)co_await release(stream);
        if(!failed(read) && stream_data.size()<=(16U<<20))job.ticket=std::move(stream_data);
        co_return read;
    };
    // 頁面引用的資源：IXpsOMPage::GetOwner → IXpsOMPageReference::CollectPartResources → 字型／影像／色彩設定檔集合。
    const auto collect_page_resources=[&](Job& job,std::uint64_t page)->Task{
        std::uint64_t reference=0;
        (void)co_await get_object(page,page_get_owner,{},reference);
        if(!reference)co_return std::uint64_t{0};
        std::uint64_t resources=0,result_code=0;
        (void)co_await get_object(reference,reference_collect_resources,{},resources);
        if(resources){
            struct Group {unsigned index;const char* content_type;};
            static constexpr Group groups[]{{3,"application/vnd.ms-opentype"},{4,""},{5,"application/vnd.ms-color.iccprofile"}};
            for(const auto& g:groups){
                if(failed(result_code))break;
                std::uint64_t collection=0;
                (void)co_await get_object(resources,g.index,{},collection);
                if(!collection)continue;
                std::uint32_t count=0;
                if(code_of([&]{store32(slot_count(),0);})==0){
                    const auto counted=co_await com(collection,collection_get_count,{slot_count()});
                    if(!failed(counted))(void)code_of([&]{count=std::min(load32(slot_count()),65536U);});
                }
                for(std::uint32_t i=0;i<count;++i){
                    std::uint64_t resource=0;
                    (void)co_await get_object(collection,collection_get_at,{i},resource);
                    if(!resource)continue;
                    const auto added=co_await add_resource_part(job,resource,g.content_type);
                    (void)co_await release(resource);
                    if(failed(added)){result_code=added;break;}
                }
                (void)co_await release(collection);
            }
            (void)co_await release(resources);
        }
        (void)co_await release(reference);
        co_return result_code;
    };
    std::uint32_t result=0;
    try{
        // ==== 匯出 ====
        if(family=="xpsprint.dll"){
            const bool one=name=="StartXpsPrintJob1";
            const unsigned job_out=one?5U:7U;
            if(!one){
                need(arg(5)==0 && u32(6)==0,e_invalidarg); // printablePagesOn 不支援
                writable(arg(8),unit);put_pointer(arg(8),0);
                if(arg(9)){writable(arg(9),unit);put_pointer(arg(9),0);}
            }else{writable(arg(6),unit);put_pointer(arg(6),0);}
            if(arg(job_out)){writable(arg(job_out),unit);put_pointer(arg(job_out),0);}
            need(arg(0)!=0,e_invalidarg);
            const auto printer=read_utf16(m,GuestAddress{arg(0)},1024);
            if(!same_printer(printer) || !native_gui_ || !runtime_.network.external_io)fail(invalid_printer_name);
            auto job=std::make_shared<Job>();
            if(arg(1))job->title=read_utf16_truncated(m,GuestAddress{arg(1)},1024);
            if(arg(2)){const auto path=read_utf16(m,GuestAddress{arg(2)},32767);need(!path.empty(),e_invalidarg);job->output=utf16_to_utf8(path);}
            job->id=reserve_print_job();need(job->id!=0,e_outofmemory);
            if(job->output.empty())job->output="C:\\x64arm-print-"+std::to_string(::getpid())+"-"+std::to_string(job->id)+".pdf";
            job->progress_event=arg(3);job->completion_event=arg(4);
            // 物件全部建立成功後才交出，失敗時放開已建立者。
            std::vector<std::pair<unsigned,std::uint64_t>> made;
            try{
                if(!one){
                    Object document;document.kind=Kind::Document;document.job=job;made.push_back({8U,create(std::move(document))});
                    if(arg(9)){Object ticket;ticket.kind=Kind::Ticket;ticket.job=job;made.push_back({9U,create(std::move(ticket))});job->ticket_handed=true;}
                }else{Object target;target.kind=Kind::Target;target.job=job;made.push_back({6U,create(std::move(target))});}
                if(arg(job_out)){Object o;o.kind=Kind::Job;o.job=job;made.push_back({job_out,create(std::move(o))});}
            }catch(...){
                for(const auto& [index,block]:made){s.objects.erase(block);(void)free_heap(m,block,gs);}
                throw;
            }
            for(const auto& [index,block]:made)put_pointer(arg(index),block);
            call.return_to(gs,0);co_return std::nullopt;
        }
        const Kind expected=family=="internal-xpsprint-job"?Kind::Job:family=="internal-xpsprint-target"?Kind::Target:
            family=="internal-xpsprint-writer"?Kind::Writer:Kind::Document;
        const auto matches=[&](Kind k){return expected==Kind::Document?(k==Kind::Document || k==Kind::Ticket || k==Kind::Sink):k==expected;};
        const auto self=[&]()->Object&{
            const auto f=s.objects.find(arg(0));need(f!=s.objects.end() && matches(f->second.kind),e_invalidarg);return f->second;
        };
        // ==== IUnknown ====
        if(name=="AddRef" || name=="Release"){
            const auto f=s.objects.find(arg(0));
            if(f==s.objects.end() || !matches(f->second.kind)){call.return_to(gs,0);co_return std::nullopt;}
            if(name=="AddRef"){if(f->second.refs<0xFFFFFFFFU)++f->second.refs;call.return_to(gs,f->second.refs);co_return std::nullopt;}
            const auto left=--f->second.refs;
            if(!left){
                // 未關閉的文件／票證串流或封裝寫入器放開最後一個參考：工作取消。
                auto job=f->second.job;
                const bool abandon=!f->second.closed && (f->second.kind==Kind::Document || f->second.kind==Kind::Ticket || f->second.kind==Kind::Writer);
                s.objects.erase(f);(void)free_heap(m,arg(0),gs);
                if(abandon && job)finish(*job,job_cancelled,cancelled);
            }
            call.return_to(gs,left);co_return std::nullopt;
        }
        if(name=="QueryInterface"){
            auto& o=self();writable(arg(2),unit);put_pointer(arg(2),0);const auto iid=read_guid(arg(1));
            bool match=iid==iid_unknown;
            switch(o.kind){
            case Kind::Job:match|=iid==iid_print_job;break;
            case Kind::Target:match|=iid==iid_package_target;break;
            case Kind::Writer:match|=iid==iid_package_writer;break;
            case Kind::Sink:match|=iid==iid_sequential_stream;break;
            default:match|=iid==iid_sequential_stream || iid==iid_print_job_stream;break;
            }
            if(!match)fail(e_nointerface);
            if(o.refs<0xFFFFFFFFU)++o.refs;put_pointer(arg(2),arg(0));
            call.return_to(gs,0);co_return std::nullopt;
        }
        const auto job_ptr=self().job;auto& job=*job_ptr;
        const Kind kind=self().kind;
        // ==== IXpsPrintJob ====
        if(name=="Cancel"){if(!job.finished)finish(job,job_cancelled,cancelled);}
        else if(name=="GetJobStatus"){
            writable(arg(1),24);
            store32(arg(1),job.id);store32(arg(1)+4,static_cast<std::uint32_t>(job.current_document));
            store32(arg(1)+8,static_cast<std::uint32_t>(job.current_page));store32(arg(1)+12,static_cast<std::uint32_t>(job.current_page_total));
            store32(arg(1)+16,job.completion);store32(arg(1)+20,job.status);
        }
        // ==== IXpsPrintJobStream／接收串流 ====
        else if(name=="Read")result=e_notimpl;
        else if(name=="Write"){
            const auto count=u32(2);
            if(arg(3)){writable(arg(3),4);store32(arg(3),0);}
            need(count==0 || arg(1)!=0,stg_invalidpointer);
            auto& o=self();
            if(kind==Kind::Sink){
                need(count<=xps::part_limit && o.sink->size()<=xps::part_limit-count,stg_mediumfull);
                const auto at=o.sink->size();o.sink->resize(at+count);
                try{m.read(GuestAddress{arg(1)},std::span(*o.sink).subspan(at));}catch(...){o.sink->resize(at);throw;}
            }else{
                if(job.completion==job_cancelled)fail(cancelled);
                need(!o.closed && !job.finished,e_unexpected);
                auto& target=kind==Kind::Ticket?job.ticket:job.document;
                const std::size_t limit=kind==Kind::Ticket?(16U<<20):xps::package_limit;
                need(count<=limit && target.size()<=limit-count,stg_mediumfull);
                const auto at=target.size();target.resize(at+count);
                try{m.read(GuestAddress{arg(1)},std::span(target).subspan(at));}catch(...){target.resize(at);throw;}
            }
            if(arg(3))store32(arg(3),count);
        }
        else if(name=="Close" && kind!=Kind::Writer){
            auto& o=self();
            if(kind!=Kind::Sink){
                if(job.completion==job_cancelled)fail(cancelled);
                need(!o.closed,e_unexpected);
                o.closed=true;
                if(kind==Kind::Ticket)job.ticket_closed=true;else job.document_closed=true;
                print_stream_job(job);
            }else o.closed=true;
        }
        // ==== IXpsOMPackageTarget ====
        else if(name=="CreateXpsOMPackageWriter"){
            writable(arg(4),unit);put_pointer(arg(4),0);
            if(job.completion==job_cancelled)fail(cancelled);
            need(!job.writer_created,job.writer_closed?e_unexpected:xps_writer_not_closed);
            need(!job.finished,e_unexpected);
            if(arg(2)){ensure_slots();const auto read=co_await read_ticket_resource(job,arg(2));if(failed(read))fail(static_cast<std::uint32_t>(read));}
            Object writer;writer.kind=Kind::Writer;writer.job=job_ptr;
            const auto block=create(std::move(writer));
            job.writer_created=true;put_pointer(arg(4),block);
        }
        // ==== IXpsOMPackageWriter ====
        else if(kind==Kind::Writer){
            if(name=="IsClosed"){writable(arg(1),4);store32(arg(1),self().closed?1U:0U);}
            else{
                if(job.completion==job_cancelled)fail(cancelled);
                need(!self().closed && !job.finished,e_unexpected);
                if(name=="StartNewDocument"){
                    need(arg(1)!=0,e_invalidarg);
                    need(job.documents<0x7FFFFFFFU,e_outofmemory);++job.documents;
                }else if(name=="AddResource"){
                    need(arg(1)!=0,e_invalidarg);ensure_slots();
                    const auto hr=co_await add_any_resource(job,arg(1));
                    if(failed(hr))fail(static_cast<std::uint32_t>(hr));
                }else if(name=="AddPage"){
                    const auto page=arg(1);need(page!=0,e_invalidarg);
                    need(job.documents!=0,xps_missing_document);
                    need(job.pages.size()<100000,e_outofmemory);
                    ensure_slots();
                    // 頁面標記：交給 IXpsOMPage::Write 一個宿主接收串流。
                    auto hr=co_await part_name(page);
                    if(failed(hr))fail(static_cast<std::uint32_t>(hr));
                    const auto page_part=part_text;
                    const auto page_key=xps::part_key(page_part);
                    Object sink;sink.kind=Kind::Sink;sink.job=job_ptr;sink.sink=std::make_shared<Bytes>();
                    const auto markup=sink.sink;
                    const auto sink_block=create(std::move(sink));
                    std::exception_ptr fault;
                    try{hr=co_await com(page,page_write,{sink_block,0});}catch(...){fault=std::current_exception();}
                    host_release(sink_block);
                    if(fault)std::rethrow_exception(fault);
                    if(failed(hr))fail(static_cast<std::uint32_t>(hr));
                    // 頁面大小：advisoryPageDimensions，沒有時 IXpsOMPage::GetPageDimensions。
                    std::uint64_t size_at=arg(2);
                    if(!size_at){size_at=slot_size();store32(size_at,0);store32(size_at+4,0);(void)co_await com(page,page_get_dimensions,{size_at});}
                    double width=static_cast<double>(std::bit_cast<float>(load32(size_at))),height=static_cast<double>(std::bit_cast<float>(load32(size_at+4)));
                    if(!std::isfinite(width) || width<0)width=0;
                    if(!std::isfinite(height) || height<0)height=0;
                    hr=co_await collect_page_resources(job,page);
                    if(failed(hr))fail(static_cast<std::uint32_t>(hr));
                    if(job.finished)fail(job.completion==job_cancelled?cancelled:e_unexpected);
                    if(!job.part_keys.count(page_key)){
                        need(job.parts.size()<xps::entry_limit,e_outofmemory);
                        job.part_keys.insert(page_key);
                        job.parts.push_back({page_part,std::move(*markup),"application/vnd.ms-package.xps-fixedpage+xml"});
                    }
                    xps::PageReference reference_entry;reference_entry.part=page_part;reference_entry.width=width;reference_entry.height=height;reference_entry.document=job.documents;
                    job.pages.push_back(std::move(reference_entry));
                }else if(name=="Close"){
                    self().closed=true;job.writer_closed=true;
                    try{
                        const auto package=xps::Package::from_parts(std::move(job.parts));
                        job.parts.clear();
                        const auto pages=job.pages;
                        output(job,package,pages);
                    }
                    catch(const xps::PackageError& e){finish(job,failed_completion,e.code);}
                }else result=e_notimpl;
            }
        }
        else result=e_notimpl;
    }
    catch(const Failure& f){result=f.code;}
    catch(const MemoryFault&){result=e_pointer;}
    catch(const std::bad_alloc&){result=e_outofmemory;}
    catch(const std::length_error&){result=e_outofmemory;}
    catch(const std::invalid_argument&){result=e_invalidarg;}
    catch(const xps::PackageError& e){result=e.code;}
    call.return_to(gs,result);
    co_return std::nullopt;
    });
}
}
