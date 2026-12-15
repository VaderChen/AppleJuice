// shell32／windows.storage 的 SHResolveLibrary(IShellItem* psiLibrary)：重新解析程式庫（.library-ms）中已移動或改名的位置。
// - 程式庫檔路徑取自 IShellItem::GetDisplayName(SIGDN_FILESYSPATH)；副檔名不是 .library-ms 回 E_INVALIDARG，
//   內容不是 libraryDescription（UTF-8 或 UTF-16LE）回 HRESULT_FROM_WIN32(ERROR_INVALID_DATA)。
// - 每個 searchConnectorDescription 的 simpleLocation/url：檔案系統路徑仍存在就保留；不存在且有 serialized（base64 的 Shell Link）時，
//   以 CLSID_ShellLink 的 IPersistStream::Load 載入、IShellLinkW::Resolve(SLR_NO_UI) 解析，取得的新路徑存在就寫回 url。
//   knownfolder: 等非路徑位置不需解析。有更新時以原編碼寫回檔案。
// - 無法解析的位置保持原狀（仍回 S_OK），與程式庫在 Explorer 中顯示為無法使用的位置一致。
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "service_callback_task.hpp"
#include "webservices_xml.hpp"
#include <algorithm>
#include <array>
#include <new>
#include <optional>
#include <string>
#include <vector>

namespace x64arm {
namespace {
using Task=service_callback::Task<std::uint64_t>;
using Guid=std::array<std::uint8_t,16>;
constexpr std::uint32_t e_invalidarg=0x80070057U,e_outofmemory=0x8007000EU,e_pointer=0x80004003U,invalid_data=0x8007000DU;
constexpr std::uint32_t sigdn_filesyspath=0x80058000U;
constexpr Guid clsid_shell_link{0x01,0x14,0x02,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
constexpr Guid iid_shell_link_w{0xf9,0x14,0x02,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
constexpr Guid iid_persist_stream{0x09,0x01,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
bool failed(std::uint64_t hr){return (static_cast<std::uint32_t>(hr)&0x80000000U)!=0;}

// XML 文字（實體已解碼）與編碼。
std::u16string xml_decode(std::u16string_view text){
    std::u16string out;
    for(std::size_t i=0;i<text.size();++i){
        if(text[i]!=u'&'){out.push_back(text[i]);continue;}
        const auto end=text.find(u';',i);if(end==std::u16string_view::npos){out.push_back(text[i]);continue;}
        const auto entity=text.substr(i+1,end-i-1);
        if(entity==u"amp")out.push_back(u'&');else if(entity==u"lt")out.push_back(u'<');else if(entity==u"gt")out.push_back(u'>');
        else if(entity==u"quot")out.push_back(u'"');else if(entity==u"apos")out.push_back(u'\'');
        else if(entity.size()>1 && entity[0]==u'#'){
            std::uint32_t value=0;bool ok=true;const bool hex=entity[1]==u'x' || entity[1]==u'X';
            for(std::size_t k=hex?2:1;k<entity.size();++k){
                const auto c=entity[k];std::uint32_t d;
                if(c>=u'0' && c<=u'9')d=c-u'0';else if(hex && c>=u'a' && c<=u'f')d=c-u'a'+10;else if(hex && c>=u'A' && c<=u'F')d=c-u'A'+10;else{ok=false;break;}
                value=value*(hex?16U:10U)+d;if(value>0x10ffff){ok=false;break;}
            }
            if(!ok){out.append(text.substr(i,end-i+1));i=end;continue;}
            if(value>=0x10000){value-=0x10000;out.push_back(static_cast<char16_t>(0xd800+(value>>10)));out.push_back(static_cast<char16_t>(0xdc00+(value&0x3ff)));}
            else out.push_back(static_cast<char16_t>(value));
        }else{out.append(text.substr(i,end-i+1));i=end;continue;}
        i=end;
    }
    return out;
}
std::u16string xml_encode(std::u16string_view text){
    std::u16string out;
    for(const auto c:text){
        if(c==u'&')out+=u"&amp;";else if(c==u'<')out+=u"&lt;";else if(c==u'>')out+=u"&gt;";else out.push_back(c);
    }
    return out;
}
bool ends_with_ci(std::u16string_view text,std::u16string_view tail){
    if(text.size()<tail.size())return false;
    for(std::size_t i=0;i<tail.size();++i)if(unicode_case_unit(text[text.size()-tail.size()+i],false)!=unicode_case_unit(tail[i],false))return false;
    return true;
}
// 檔案系統路徑（磁碟代號或 UNC）；knownfolder: 等其他位置不解析。
bool file_path(std::u16string_view path){
    return (path.size()>=3 && path[1]==u':' && (path[2]==u'\\' || path[2]==u'/')) || path.starts_with(u"\\\\");
}
struct Location {std::size_t url_begin{},url_end{};std::u16string url;std::optional<std::string> serialized;};
// searchConnectorDescription 區段內 simpleLocation 的 url 與 serialized。
std::vector<Location> locations(std::u16string_view xml){
    std::vector<Location> out;std::size_t at=0;
    for(;;){
        const auto open=xml.find(u"<searchConnectorDescription",at);if(open==std::u16string_view::npos)break;
        const auto close=xml.find(u"</searchConnectorDescription>",open);if(close==std::u16string_view::npos)break;
        at=close+1;
        const auto block=xml.substr(0,close);
        const auto simple=block.find(u"<simpleLocation",open);if(simple==std::u16string_view::npos)continue;
        const auto url_open=block.find(u"<url>",simple);if(url_open==std::u16string_view::npos)continue;
        const auto url_close=block.find(u"</url>",url_open);if(url_close==std::u16string_view::npos)continue;
        Location l;l.url_begin=url_open+5;l.url_end=url_close;l.url=xml_decode(xml.substr(l.url_begin,l.url_end-l.url_begin));
        const auto serial_open=block.find(u"<serialized>",simple);
        if(serial_open!=std::u16string_view::npos){
            const auto serial_close=block.find(u"</serialized>",serial_open);
            if(serial_close!=std::u16string_view::npos)
                l.serialized=wsxml::base64_decode(utf16_to_utf8_lossy(xml.substr(serial_open+12,serial_close-serial_open-12)));
        }
        out.push_back(std::move(l));
    }
    return out;
}
}

std::span<const WindowsServiceDescriptor> shell_library_service_descriptors(){
    static const WindowsServiceDescriptor rows[]{{"shell32.dll","SHResolveLibrary",1}};
    return rows;
}

std::optional<std::uint32_t> WindowsServices::invoke_shell_library(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    return nested_continuation(state,memory,service.symbol,[this,service](GuestState& gs,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
    const WindowsCall call(gs,m,service);
    const auto item=call(0);
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const std::uint64_t mask=x86_?0xFFFFFFFFULL:~0ULL;
    const auto api=[&](std::string_view f,std::string_view symbol,std::vector<std::uint64_t> values)->Task{
        co_return co_await service_callback::call_value(resolve(f,symbol).value,std::move(values));
    };
    const auto method=[&](std::uint64_t object,unsigned index){return m.load(GuestAddress{(m.load(GuestAddress{object},bits)&mask)+std::uint64_t{index}*unit},bits)&mask;};
    const auto com=[&](std::uint64_t object,unsigned index,std::vector<std::uint64_t> args)->Task{
        args.insert(args.begin(),object);
        co_return (co_await service_callback::call_value(method(object,index),std::move(args)))&0xffffffffULL;
    };
    GuestScratch scratch(*this,m,gs);
    std::uint64_t result=0;
    try{
        if(!item){call.return_to(gs,e_invalidarg);co_return std::nullopt;}
        const auto slot=scratch.allocate(64);if(!slot){call.return_to(gs,e_outofmemory);co_return std::nullopt;}
        m.store(GuestAddress{slot},bits,0);
        // 程式庫檔路徑。
        auto hr=co_await com(item,5,{sigdn_filesyspath,slot});
        if(failed(hr)){call.return_to(gs,hr);co_return std::nullopt;}
        const auto text=m.load(GuestAddress{slot},bits)&mask;
        const auto path=text?read_utf16(m,GuestAddress{text},32767):std::u16string{};
        if(text)(void)co_await api("ole32.dll","CoTaskMemFree",{text});
        if(!ends_with_ci(path,u".library-ms")){call.return_to(gs,e_invalidarg);co_return std::nullopt;}
        // 讀取檔案（最多 4 MiB）。
        const auto name=scratch.text(path);if(!name){call.return_to(gs,e_outofmemory);co_return std::nullopt;}
        const auto invalid=x86_?0xffffffffULL:~0ULL;
        auto handle=co_await api("kernel32.dll","CreateFileW",{name,0x80000000U,1,0,3,0x80,0}); // GENERIC_READ、FILE_SHARE_READ、OPEN_EXISTING
        if(handle==invalid || !handle){
            const auto error=static_cast<std::uint32_t>(co_await api("kernel32.dll","GetLastError",{}));
            call.return_to(gs,error?(0x80070000U|(error&0xffffU)):0x80004005U);co_return std::nullopt;
        }
        const auto size=static_cast<std::uint32_t>(co_await api("kernel32.dll","GetFileSize",{handle,0}));
        std::vector<std::uint8_t> bytes;
        if(size!=0xffffffffU && size<=(4U<<20)){
            const auto buffer=scratch.allocate(std::max<std::size_t>(size,1));
            if(buffer){
                m.store(GuestAddress{slot},32,0);
                if(co_await api("kernel32.dll","ReadFile",{handle,buffer,size,slot,0})){
                    bytes.resize(static_cast<std::uint32_t>(m.load(GuestAddress{slot},32)));m.read(GuestAddress{buffer},bytes);
                }
            }
        }
        (void)co_await api("kernel32.dll","CloseHandle",{handle});
        // 編碼：UTF-16LE（BOM）或 UTF-8（可有 BOM）。
        const bool utf16=bytes.size()>=2 && bytes[0]==0xff && bytes[1]==0xfe;
        std::u16string xml;
        if(utf16){for(std::size_t i=2;i+1<bytes.size();i+=2)xml.push_back(static_cast<char16_t>(bytes[i]|(bytes[i+1]<<8)));}
        else{
            const std::size_t skip=bytes.size()>=3 && bytes[0]==0xef && bytes[1]==0xbb && bytes[2]==0xbf?3:0;
            xml=utf8_to_utf16_lossy(std::string_view(reinterpret_cast<const char*>(bytes.data())+skip,bytes.size()-skip));
        }
        if(xml.find(u"<libraryDescription")==std::u16string::npos){call.return_to(gs,invalid_data);co_return std::nullopt;}
        auto list=locations(xml);
        bool changed=false;
        // 由後往前替換，前面的位移不受影響。
        for(auto it=list.rbegin();it!=list.rend();++it){
            auto& l=*it;
            if(!file_path(l.url))continue;
            const auto target=scratch.text(l.url);if(!target)continue;
            if(static_cast<std::uint32_t>(co_await api("kernel32.dll","GetFileAttributesW",{target}))!=0xffffffffU)continue;
            if(!l.serialized || l.serialized->empty())continue;
            // 以 Shell Link 解析：CoCreateInstance → IPersistStream::Load(記憶體串流) → Resolve(SLR_NO_UI) → GetPath。
            const auto guids=scratch.allocate(48),data=scratch.allocate(l.serialized->size()),resolved=scratch.allocate(2*32768);
            if(!guids || !data || !resolved)continue;
            m.write(GuestAddress{guids},clsid_shell_link);m.write(GuestAddress{guids+16},iid_shell_link_w);m.write(GuestAddress{guids+32},iid_persist_stream);
            m.write(GuestAddress{data},std::span(reinterpret_cast<const std::uint8_t*>(l.serialized->data()),l.serialized->size()));
            m.store(GuestAddress{slot},bits,0);
            if(failed(co_await api("ole32.dll","CoCreateInstance",{guids,0,1,guids+16,slot})))continue;
            const auto link=m.load(GuestAddress{slot},bits)&mask;
            bool found=false;
            m.store(GuestAddress{slot},bits,0);
            if(!failed(co_await com(link,0,{guids+32,slot}))){
                const auto persist=m.load(GuestAddress{slot},bits)&mask;
                const auto stream=co_await api("shlwapi.dll","SHCreateMemStream",{data,static_cast<std::uint32_t>(l.serialized->size())})&mask;
                std::uint64_t loaded=0x80004005U;
                if(stream){loaded=co_await com(persist,5,{stream});(void)co_await com(stream,2,{});}
                (void)co_await com(persist,2,{});
                if(!failed(loaded) && !failed(co_await com(link,19,{0,1U}))){ // Resolve(NULL, SLR_NO_UI)
                    m.store(GuestAddress{resolved},16,0);
                    if(co_await com(link,3,{resolved,32768,0,0})==0){ // GetPath(..., 0)
                        const auto now=read_utf16(m,GuestAddress{resolved},32767);
                        const auto check=scratch.text(now);
                        if(!now.empty() && check && static_cast<std::uint32_t>(co_await api("kernel32.dll","GetFileAttributesW",{check}))!=0xffffffffU){
                            xml.replace(l.url_begin,l.url_end-l.url_begin,xml_encode(now));found=true;
                        }
                    }
                }
            }
            (void)co_await com(link,2,{});
            changed=changed || found;
        }
        if(changed){
            std::vector<std::uint8_t> out;
            if(utf16){out={0xff,0xfe};for(const auto c:xml){out.push_back(static_cast<std::uint8_t>(c));out.push_back(static_cast<std::uint8_t>(c>>8));}}
            else{
                if(bytes.size()>=3 && bytes[0]==0xef && bytes[1]==0xbb && bytes[2]==0xbf)out={0xef,0xbb,0xbf};
                const auto utf8=utf16_to_utf8_lossy(xml);out.insert(out.end(),utf8.begin(),utf8.end());
            }
            const auto buffer=scratch.allocate(out.size());if(!buffer){call.return_to(gs,e_outofmemory);co_return std::nullopt;}
            m.write(GuestAddress{buffer},out);
            handle=co_await api("kernel32.dll","CreateFileW",{name,0x40000000U,0,0,2,0x80,0}); // GENERIC_WRITE、CREATE_ALWAYS
            if(handle==invalid || !handle){
                const auto error=static_cast<std::uint32_t>(co_await api("kernel32.dll","GetLastError",{}));
                call.return_to(gs,error?(0x80070000U|(error&0xffffU)):0x80004005U);co_return std::nullopt;
            }
            m.store(GuestAddress{slot},32,0);
            const bool written=co_await api("kernel32.dll","WriteFile",{handle,buffer,static_cast<std::uint32_t>(out.size()),slot,0})!=0 &&
                m.load(GuestAddress{slot},32)==out.size();
            (void)co_await api("kernel32.dll","CloseHandle",{handle});
            if(!written)result=0x8007001DU; // ERROR_WRITE_FAULT
        }
    }catch(const MemoryFault&){result=e_pointer;}
    catch(const std::bad_alloc&){result=e_outofmemory;}
    call.return_to(gs,result);
    co_return std::nullopt;
    });
}
}
