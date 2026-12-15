// sxs.dll：Win32 並存組件的 IAssemblyCache 與 IAssemblyName（CreateAssemblyCache、CreateAssemblyNameObject）。
// - 存放區沿用啟用內容的 WinSxS 配置（windows_activation_manifest.hpp 的 sxs_key／sxs_manifest_path／sxs_assembly_directory）：
//   InstallAssembly 依資訊清單的 assemblyIdentity 把資訊清單與 <file> 列出的檔案複製進存放區；之後啟用內容解析相依組件時，
//   私有組件找不到就到存放區查詢。資訊清單以啟用內容相同的解析器讀取（不接受 DTD、外部實體）。
// - 文字識別：「名稱,屬性="值",…」；屬性 language、processorArchitecture、publicKeyToken、type、version（不分大小寫，其他屬性略過），
//   GetDisplayName 依屬性名稱字母順序輸出已設定的屬性。
// - IAssemblyName 屬性：ASM_NAME_NAME、ASM_NAME_CULTURE（language）、ASM_NAME_PUBLIC_KEY_TOKEN、ASM_NAME_ARCHITECTURE
//   以 UTF-16 字串存取；ASM_NAME_MAJOR_VERSION～REVISION_NUMBER 為 WORD。
// - CreateAssemblyCacheItem：串流寫入 C:\Windows\WinSxS\Temp\<隨機>\（客體 SHCreateStreamOnFileEx 建立的檔案串流），
//   Commit 以 STREAM_FORMAT_WIN32_MANIFEST 的串流當資訊清單安裝，之後刪除暫存檔。
// - 不支援：安裝參考（FUSION_INSTALL_REFERENCE 只檢查格式，不保存）、發行者原則（win32-policy 資訊清單照一般組件存放，
//   不套用重新導向）、CreateAssemblyScavenger（E_NOTIMPL）。
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "windows_activation_manifest.hpp"
#include "service_callback_task.hpp"
#include <openssl/rand.h>
#include <algorithm>
#include <array>
#include <functional>
#include <map>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace x64arm {
namespace {
using Task=service_callback::Task<std::uint64_t>;
using Guid=std::array<std::uint8_t,16>;
struct Failure {std::uint32_t code;};
[[noreturn]] void fail(std::uint32_t code){throw Failure{code};}
void need(bool ok,std::uint32_t code){if(!ok)fail(code);}
bool failed(std::uint64_t hr){return (hr&0x80000000ULL)!=0;}
constexpr std::uint32_t e_invalidarg=0x80070057U,e_outofmemory=0x8007000EU,e_pointer=0x80004003U,e_nointerface=0x80004002U,
    e_fail=0x80004005U,e_notimpl=0x80004001U,e_insufficient=0x8007007AU,s_false=1;
constexpr std::uint32_t sxs_not_found=0x800736B3U,sxs_format=0x800736B4U,fusion_invalid_name=0x80131047U,
    refreshed=2; // install() 的內部結果：已安裝且依要求重新複製
constexpr Guid iid_unknown{0,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
// IID_IAssemblyCache {E707DCDE-D1CD-11D2-BAB9-00C04F8ECEAE}、IID_IAssemblyName {CD193BC0-B4BC-11D2-9833-00C04FC31D2E}、
// IID_IAssemblyCacheItem {9E3AAEB4-D1CD-11D2-BAB9-00C04F8ECEAE}
constexpr Guid iid_cache{0xde,0xdc,0x07,0xe7,0xcd,0xd1,0xd2,0x11,0xba,0xb9,0x00,0xc0,0x4f,0x8e,0xce,0xae};
constexpr Guid iid_name{0xc0,0x3b,0x19,0xcd,0xbc,0xb4,0xd2,0x11,0x98,0x33,0x00,0xc0,0x4f,0xc3,0x1d,0x2e};
constexpr Guid iid_item{0xb4,0xae,0x3a,0x9e,0xcd,0xd1,0xd2,0x11,0xba,0xb9,0x00,0xc0,0x4f,0x8e,0xce,0xae};
enum class Kind {Cache,Name,Item};
constexpr std::string_view family_of(Kind k){return k==Kind::Cache?"internal-sxs-cache":k==Kind::Name?"internal-sxs-name":"internal-sxs-item";}
struct Item {std::u16string directory,manifest;std::vector<std::u16string> streams;bool done{};};
struct Object {Kind kind{};std::uint32_t refs{1};activation::Identity identity;Item item;};

char16_t lower(char16_t c){return c>=u'A' && c<=u'Z'?static_cast<char16_t>(c-u'A'+u'a'):c;}
bool same_text(std::u16string_view a,std::u16string_view b){
    if(a.size()!=b.size())return false;
    for(std::size_t i=0;i<a.size();++i)if(lower(a[i])!=lower(b[i]))return false;
    return true;
}
std::u16string trim(std::u16string_view v){
    while(!v.empty() && (v.front()==u' ' || v.front()==u'\t'))v.remove_prefix(1);
    while(!v.empty() && (v.back()==u' ' || v.back()==u'\t'))v.remove_suffix(1);
    return std::u16string(v);
}
// 「名稱,屬性="值",…」；值必須加引號。
activation::Identity parse_display(std::u16string_view text){
    activation::Identity id;
    const auto comma=text.find(u',');
    id.name=trim(text.substr(0,comma));
    need(!id.name.empty() && id.name.find_first_of(u"\\/\"=")==std::u16string::npos,e_invalidarg);
    auto rest=comma==std::u16string_view::npos?std::u16string_view{}:text.substr(comma+1);
    while(!rest.empty()){
        const auto equal=rest.find(u'=');need(equal!=std::u16string_view::npos,e_invalidarg);
        const auto key=trim(rest.substr(0,equal));
        auto value=rest.substr(equal+1);
        while(!value.empty() && value.front()==u' ')value.remove_prefix(1);
        need(!value.empty() && value.front()==u'"',e_invalidarg);
        const auto close=value.find(u'"',1);need(close!=std::u16string_view::npos,e_invalidarg);
        const std::u16string data(value.substr(1,close-1));
        if(same_text(key,u"version"))id.version=data;
        else if(same_text(key,u"type"))id.type=data;
        else if(same_text(key,u"processorArchitecture"))id.architecture=data;
        else if(same_text(key,u"publicKeyToken"))id.token=data;
        else if(same_text(key,u"language"))id.language=data;
        rest=value.substr(close+1);
        while(!rest.empty() && rest.front()==u' ')rest.remove_prefix(1);
        if(!rest.empty()){need(rest.front()==u',',e_invalidarg);rest.remove_prefix(1);}
    }
    // 識別欄位會組成存放區路徑：只接受 activation::valid_identity_field 允許的字元，版本須為數字段。
    // 名稱同樣組成存放區路徑：沿用 activation::valid_identity 的名稱規則（safe_relative 且不含 \ / :）。
    need(activation::safe_relative(id.name) && id.name.find_first_of(u"\\/:")==std::u16string::npos,fusion_invalid_name);
    need(activation::valid_identity_field(id.architecture) && activation::valid_identity_field(id.token) &&
         activation::valid_identity_field(id.language) && activation::valid_identity_field(id.type) &&
         (id.version.empty() || activation::valid_version(id.version)),fusion_invalid_name);
    return id;
}
std::u16string display_of(const activation::Identity& id){
    std::u16string text=id.name;
    const auto add=[&](std::u16string_view key,const std::u16string& value){if(!value.empty())text+=u","+std::u16string(key)+u"=\""+value+u"\"";};
    add(u"language",id.language);add(u"processorArchitecture",id.architecture);add(u"publicKeyToken",id.token);
    add(u"type",id.type);add(u"version",id.version);
    return text;
}
// 版本「a.b.c.d」的四個 WORD；缺少的部分為 0。
std::optional<std::array<std::uint16_t,4>> version_parts(std::u16string_view text){
    if(text.empty())return std::nullopt;
    std::array<std::uint16_t,4> parts{};std::size_t index=0;std::uint32_t value=0;bool digit=false;
    for(const auto c:text){
        if(c==u'.'){if(!digit || index>=3)return std::nullopt;parts[index++]=static_cast<std::uint16_t>(value);value=0;digit=false;continue;}
        if(c<u'0' || c>u'9')return std::nullopt;
        value=value*10+static_cast<std::uint32_t>(c-u'0');if(value>65535)return std::nullopt;digit=true;
    }
    if(!digit)return std::nullopt;
    parts[index]=static_cast<std::uint16_t>(value);
    return parts;
}
std::u16string version_text(const std::array<std::uint16_t,4>& parts){
    std::u16string text;
    for(std::size_t i=0;i<4;++i){
        if(i)text+=u'.';
        const auto digits=std::to_string(parts[i]);
        for(const auto c:digits)text+=static_cast<char16_t>(c);
    }
    return text;
}
}

struct SxsState {std::map<std::uint64_t,Object> objects;std::map<std::string,std::uint64_t,std::less<>> vtables;};

std::span<const WindowsServiceDescriptor> sxs_service_descriptors(){
    static const std::vector<WindowsServiceDescriptor> rows=[]{
        std::vector<WindowsServiceDescriptor> r{{"sxs.dll","CreateAssemblyCache",2,0,0,2},{"sxs.dll","CreateAssemblyNameObject",4,0,0,4}};
        const auto unknown=[&](std::string_view f){r.push_back({f,"QueryInterface",3});r.push_back({f,"AddRef",1});r.push_back({f,"Release",1});};
        constexpr auto cache=family_of(Kind::Cache),name=family_of(Kind::Name),item=family_of(Kind::Item);
        unknown(cache);
        r.push_back({cache,"UninstallAssembly",5,0,0,2});r.push_back({cache,"QueryAssemblyInfo",4,0,0,2});
        r.push_back({cache,"CreateAssemblyCacheItem",5,0,0,2});r.push_back({cache,"CreateAssemblyScavenger",2});
        r.push_back({cache,"InstallAssembly",4,0,0,2});
        unknown(name);
        r.push_back({name,"SetProperty",4,0,0,0xA});r.push_back({name,"GetProperty",4,0,0,2});r.push_back({name,"Finalize",1});
        r.push_back({name,"GetDisplayName",4,0,0,8});
        // Reserved(REFIID, IUnknown*, IUnknown*, LPCOLESTR, LONGLONG, LPVOID, DWORD, void**)：第 5 個引數是 64 位元。
        r.push_back({name,"Reserved",9,1U<<5,0,1U<<7});
        r.push_back({name,"GetName",3});r.push_back({name,"GetVersion",3});r.push_back({name,"IsEqual",3,0,0,4});r.push_back({name,"Clone",2});
        unknown(item);
        r.push_back({item,"CreateStream",7,0,0,0x1A});r.push_back({item,"Commit",3,0,0,2});r.push_back({item,"AbortItem",1});
        return r;
    }();
    return rows;
}

std::optional<std::uint32_t> WindowsServices::invoke_sxs(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(!sxs_)sxs_=std::make_shared<SxsState>();
    return nested_continuation(state,memory,service.symbol,[this,service](GuestState& gs,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
    const WindowsCall call(gs,m,service);
    const std::string_view family=service.family,name=service.symbol;
    std::vector<std::uint64_t> a;for(unsigned i=0;i<service.arguments;++i)a.push_back(call(i));
    const auto arg=[&](unsigned i){return i<a.size()?a[i]:0;};
    const auto keep=sxs_;auto& s=*keep;
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const std::uint64_t mask=x86_?0xFFFFFFFFULL:~0ULL;
    const std::u16string_view process_architecture=x86_?u"x86":u"amd64";
    const auto u32=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
    const auto store32=[&](std::uint64_t p,std::uint32_t v){m.store(GuestAddress{p},32,v);};
    const auto put_pointer=[&](std::uint64_t p,std::uint64_t v){m.store(GuestAddress{p},bits,v);};
    const auto text=[&](std::uint64_t p){return p?read_utf16(m,GuestAddress{p},32767):std::u16string{};};
    const auto code_of=[&](auto&& body)->std::uint32_t{
        try{body();return 0;}
        catch(const Failure& f){return f.code;}
        catch(const MemoryFault&){return e_pointer;}
        catch(const SecurityDescriptorError& e){return e.code==2 || e.code==3?(0x80070000U|e.code):sxs_format;}
        catch(const std::bad_alloc&){return e_outofmemory;}
        catch(const std::exception&){return e_fail;}
    };
    const auto vtable=[&](std::string_view f)->std::uint64_t{
        if(const auto found=s.vtables.find(f);found!=s.vtables.end())return found->second;
        std::vector<std::string_view> methods;for(const auto& row:sxs_service_descriptors())if(row.family==f)methods.push_back(row.symbol);
        const auto table=runtime_allocate(m,std::vector<std::uint8_t>(methods.size()*unit,0));need(table!=0,e_outofmemory);
        for(std::size_t i=0;i<methods.size();++i)m.store(GuestAddress{table+i*unit},bits,resolve(f,methods[i]).value);
        s.vtables.emplace(std::string(f),table);return table;
    };
    const auto create=[&](Object o)->std::uint64_t{
        need(s.objects.size()<65536,e_outofmemory);
        const auto table=vtable(family_of(o.kind));
        const auto block=allocate_heap(m,unit);need(block!=0,e_outofmemory);
        m.store(GuestAddress{block},bits,table);s.objects.emplace(block,std::move(o));return block;
    };
    const auto find=[&](std::uint64_t block,Kind kind)->Object*{const auto f=s.objects.find(block);return f!=s.objects.end() && f->second.kind==kind?&f->second:nullptr;};
    const auto api=[&](std::string_view f,std::string_view symbol,std::vector<std::uint64_t> args)->Task{
        co_return co_await service_callback::call_value(resolve(f,symbol).value,std::move(args));
    };
    // 客體暫存字串（UTF-16），呼叫結束時釋放。
    std::vector<std::uint64_t> temporaries;
    struct Guard {std::function<void()> release;~Guard(){release();}} guard{[&]{for(const auto p:temporaries)(void)free_heap(m,p,gs);}};
    const auto guest_text=[&](std::u16string_view value)->std::uint64_t{
        const auto bytes=utf16_bytes(value);
        const auto p=allocate_heap(m,bytes.size());need(p!=0,e_outofmemory);
        temporaries.push_back(p);m.write(GuestAddress{p},bytes);return p;
    };
    const auto last_error=[&]()->Task{
        const auto e=static_cast<std::uint32_t>(co_await api("kernel32.dll","GetLastError",{}));
        co_return std::uint64_t{e?(0x80070000U|(e&0xffffU)):e_fail};
    };
    // 檔案作業經客體 API（沙盒的檔案系統、權限與共用語義）。
    const auto make_directory=[&](std::u16string_view path)->Task{
        std::uint64_t p=0;if(const auto error=code_of([&]{p=guest_text(path);}))co_return std::uint64_t{error};
        if(co_await api("kernel32.dll","CreateDirectoryW",{p,0}))co_return std::uint64_t{0};
        const auto e=static_cast<std::uint32_t>(co_await api("kernel32.dll","GetLastError",{}));
        co_return std::uint64_t{e==183?0U:(0x80070000U|(e&0xffffU))};
    };
    // 建立路徑上的各層目錄（不含最後一段）。
    const auto make_parents=[&](std::u16string_view path)->Task{
        for(auto at=path.find(u'\\',3);at!=std::u16string_view::npos;at=path.find(u'\\',at+1)){
            const auto hr=co_await make_directory(path.substr(0,at));
            if(failed(hr))co_return hr;
        }
        co_return std::uint64_t{0};
    };
    const auto copy_file=[&](std::u16string_view from,std::u16string_view to)->Task{
        std::uint64_t f=0,t=0;if(const auto error=code_of([&]{f=guest_text(from);t=guest_text(to);}))co_return std::uint64_t{error};
        if(co_await api("kernel32.dll","CopyFileW",{f,t,0}))co_return std::uint64_t{0};
        co_return co_await last_error();
    };
    const auto remove_file=[&](std::u16string_view path)->Task{
        std::uint64_t p=0;if(const auto error=code_of([&]{p=guest_text(path);}))co_return std::uint64_t{error};
        co_return co_await api("kernel32.dll","DeleteFileW",{p});
    };
    const auto remove_directory=[&](std::u16string_view path)->Task{
        std::uint64_t p=0;if(const auto error=code_of([&]{p=guest_text(path);}))co_return std::uint64_t{error};
        co_return co_await api("kernel32.dll","RemoveDirectoryW",{p});
    };
    // 刪除組件目錄下的檔案與其子目錄（由深到淺）。
    const auto remove_tree=[&](std::u16string_view root,const std::vector<std::u16string>& relative)->Task{
        std::vector<std::u16string> directories;
        for(const auto& file:relative){
            (void)co_await remove_file(activation::append_path(std::u16string(root),file));
            for(auto at=file.find(u'\\');at!=std::u16string::npos;at=file.find(u'\\',at+1))directories.push_back(file.substr(0,at));
        }
        std::sort(directories.begin(),directories.end(),[](const auto& x,const auto& y){return x.size()>y.size();});
        directories.erase(std::unique(directories.begin(),directories.end()),directories.end());
        for(const auto& d:directories)(void)co_await remove_directory(activation::append_path(std::u16string(root),d));
        (void)co_await remove_directory(root);
        co_return std::uint64_t{0};
    };
    // 安裝鍵：不分架構的組件記在 none 下（與 activation::resolve 的查詢一致）。
    const auto key_of=[&](const activation::Identity& id){return activation::sxs_key(id,activation::sxs_install_architecture(id));};
    const auto manifest_of=[&](std::u16string_view path,activation::Manifest& manifest)->std::uint32_t{
        return code_of([&]{
            manifest=activation::parse(activation::read_manifest(filesystem_,path));
            need(manifest.identity.has_value() && !manifest.identity->name.empty(),sxs_format);
        });
    };
    const auto installed=[&](std::u16string_view key){
        activation::Manifest ignored;return manifest_of(activation::sxs_manifest_path(key),ignored)==0;
    };
    // 依顯示名稱找已安裝的組件：依 sxs_lookup_architectures 的順序嘗試各鍵，回傳鍵與資訊清單。
    const auto lookup=[&](const activation::Identity& id,std::u16string& key,activation::Manifest& manifest)->bool{
        for(const auto& candidate:activation::sxs_lookup_architectures(id,process_architecture)){
            const auto k=activation::sxs_key(id,candidate);
            if(manifest_of(activation::sxs_manifest_path(k),manifest)==0){key=k;return true;}
        }
        return false;
    };
    // 依資訊清單安裝：回傳 S_OK（新安裝）、refreshed（已安裝且依要求更新）、S_FALSE（已安裝且未要求更新）或錯誤。
    const auto install=[&](std::u16string_view path,bool refresh)->Task{
        activation::Manifest manifest;
        if(const auto error=manifest_of(path,manifest))co_return std::uint64_t{error};
        const auto& id=*manifest.identity;
        if(id.version.empty() || !version_parts(id.version) || !activation::valid_identity(id))co_return std::uint64_t{sxs_format};
        const auto key=key_of(id);
        const bool present=installed(key);
        if(present && !refresh)co_return std::uint64_t{s_false};
        const auto source=activation::directory(path);
        const auto target=activation::sxs_assembly_directory(key);
        for(const auto& file:manifest.files){
            auto hr=co_await make_parents(activation::append_path(target,file));
            if(!failed(hr))hr=co_await copy_file(activation::append_path(source,file),activation::append_path(target,file));
            if(failed(hr))co_return hr;
        }
        const auto destination=activation::sxs_manifest_path(key);
        auto hr=co_await make_parents(destination);
        if(!failed(hr))hr=co_await copy_file(path,destination);
        if(failed(hr))co_return hr;
        co_return std::uint64_t{present?refreshed:0U};
    };
    const auto check_reference=[&](std::uint64_t p){
        if(!p)return;
        // FUSION_INSTALL_REFERENCE：cbSize、dwFlags、guidScheme、szIdentifier、szNonCannonicalData。
        need(m.load(GuestAddress{p},32)>=static_cast<std::uint64_t>(24U+2U*unit),e_invalidarg);
        need(m.load(GuestAddress{p+4},32)==0,e_invalidarg);
    };

    std::uint64_t result=0;
    try{
        if(name=="CreateAssemblyCache"){
            need(arg(0)!=0,e_invalidarg);put_pointer(arg(0),0);
            Object o;o.kind=Kind::Cache;put_pointer(arg(0),create(std::move(o)));
        }else if(name=="CreateAssemblyNameObject"){
            need(arg(0)!=0,e_invalidarg);put_pointer(arg(0),0);
            Object o;o.kind=Kind::Name;
            if(arg(1)){
                need((u32(2)&1U)!=0,e_invalidarg); // CANOF_PARSE_DISPLAY_NAME
                const auto display=text(arg(1));need(!display.empty(),e_invalidarg);
                o.identity=parse_display(display);
            }else need(u32(2)==0,e_invalidarg);
            put_pointer(arg(0),create(std::move(o)));
        }else{
            Kind kind=Kind::Cache;
            if(family==family_of(Kind::Name))kind=Kind::Name;else if(family==family_of(Kind::Item))kind=Kind::Item;
            const auto self=arg(0);
            auto* o=find(self,kind);need(o!=nullptr,e_pointer);
            if(name=="QueryInterface"){
                need(arg(2)!=0,e_pointer);put_pointer(arg(2),0);
                Guid iid{};m.read(GuestAddress{arg(1)},iid);
                const auto& own=kind==Kind::Cache?iid_cache:kind==Kind::Name?iid_name:iid_item;
                need(iid==iid_unknown || iid==own,e_nointerface);
                ++o->refs;put_pointer(arg(2),self);
            }else if(name=="AddRef")result=++o->refs;
            else if(name=="Release"){
                result=--o->refs;
                if(!o->refs){
                    // 未提交的快取項目：刪除暫存串流。
                    if(kind==Kind::Item && !o->item.done){
                        const auto item=o->item;s.objects.erase(self);(void)free_heap(m,self,gs);
                        (void)co_await remove_tree(item.directory,item.streams);
                    }else{s.objects.erase(self);(void)free_heap(m,self,gs);}
                }
            }else if(kind==Kind::Name){
                auto& id=o->identity;
                const auto write_string=[&](std::u16string_view value,std::uint64_t buffer,std::uint64_t length_at,bool bytes){
                    need(length_at!=0,e_invalidarg);
                    const auto available=static_cast<std::uint32_t>(m.load(GuestAddress{length_at},32));
                    const auto needed=static_cast<std::uint32_t>((value.size()+1)*(bytes?2U:1U));
                    store32(length_at,needed);
                    need(buffer!=0 && available>=needed,e_insufficient);
                    m.write(GuestAddress{buffer},utf16_bytes(value));
                };
                if(name=="GetProperty"){
                    need(arg(3)!=0,e_invalidarg);
                    const auto id_value=u32(1);
                    const std::u16string* field=id_value==3?&id.name:id_value==8?&id.language:id_value==1?&id.token:id_value==27?&id.architecture:nullptr;
                    if(field){
                        if(field->empty())store32(arg(3),0);
                        else write_string(*field,arg(2),arg(3),true);
                    }else if(id_value>=4 && id_value<=7){
                        const auto parts=version_parts(id.version);
                        if(!parts)store32(arg(3),0);
                        else{
                            const auto available=static_cast<std::uint32_t>(m.load(GuestAddress{arg(3)},32));
                            store32(arg(3),2);need(arg(2)!=0 && available>=2,e_insufficient);
                            m.store(GuestAddress{arg(2)},16,(*parts)[id_value-4]);
                        }
                    }else store32(arg(3),0);
                }else if(name=="SetProperty"){
                    const auto id_value=u32(1);const auto size=u32(3);
                    const auto read_string=[&]{
                        if(!arg(2) || !size)return std::u16string{};
                        need(size%2==0,e_invalidarg);
                        auto value=read_utf16(m,GuestAddress{arg(2)},size/2);
                        return value;
                    };
                    if(id_value==3)id.name=read_string();
                    else if(id_value==8)id.language=read_string();
                    else if(id_value==1)id.token=read_string();
                    else if(id_value==27)id.architecture=read_string();
                    else if(id_value>=4 && id_value<=7){
                        need(arg(2)!=0 && size>=2,e_invalidarg);
                        auto parts=version_parts(id.version).value_or(std::array<std::uint16_t,4>{});
                        parts[id_value-4]=static_cast<std::uint16_t>(m.load(GuestAddress{arg(2)},16));
                        id.version=version_text(parts);
                    }else fail(e_invalidarg);
                }else if(name=="Finalize")result=0;
                else if(name=="GetDisplayName")write_string(display_of(id),arg(1),arg(2),false);
                else if(name=="GetName")write_string(id.name,arg(2),arg(1),false);
                else if(name=="GetVersion"){
                    need(arg(1)!=0 && arg(2)!=0,e_invalidarg);
                    const auto parts=version_parts(id.version);need(parts.has_value(),fusion_invalid_name);
                    store32(arg(1),(static_cast<std::uint32_t>((*parts)[0])<<16)|(*parts)[1]);
                    store32(arg(2),(static_cast<std::uint32_t>((*parts)[2])<<16)|(*parts)[3]);
                }else if(name=="IsEqual"){
                    const auto* other=find(arg(1),Kind::Name);need(other!=nullptr,e_invalidarg);
                    const auto& b=other->identity;
                    auto flags=u32(2);if(flags&0x100U)flags=0xffU; // ASM_CMPF_DEFAULT
                    bool equal=true;
                    if(flags&1U)equal=equal && same_text(id.name,b.name);
                    const auto pa=version_parts(id.version).value_or(std::array<std::uint16_t,4>{}),pb=version_parts(b.version).value_or(std::array<std::uint16_t,4>{});
                    for(unsigned i=0;i<4;++i)if(flags&(2U<<i))equal=equal && pa[i]==pb[i];
                    if(flags&0x20U)equal=equal && same_text(id.token,b.token);
                    if(flags&0x40U)equal=equal && same_text(id.language,b.language);
                    result=equal?0U:s_false;
                }else if(name=="Clone"){
                    need(arg(1)!=0,e_invalidarg);put_pointer(arg(1),0);
                    Object copy;copy.kind=Kind::Name;copy.identity=id;put_pointer(arg(1),create(std::move(copy)));
                }else result=e_notimpl; // Reserved
            }else if(kind==Kind::Cache){
                if(name=="InstallAssembly"){
                    need(arg(2)!=0,e_invalidarg);check_reference(arg(3));
                    const auto path=text(arg(2));need(!path.empty(),e_invalidarg);
                    const auto hr=co_await install(path,(u32(1)&3U)!=0);
                    result=hr==s_false || hr==refreshed?0U:hr;
                }else if(name=="QueryAssemblyInfo"){
                    need(arg(2)!=0,e_invalidarg);
                    const auto id=parse_display(text(arg(2)));need(!id.version.empty(),e_invalidarg);
                    std::u16string key;activation::Manifest manifest;
                    need(lookup(id,key,manifest),sxs_not_found);
                    if(arg(3)){
                        // ASSEMBLY_INFO：cbAssemblyInfo、dwAssemblyFlags、uliAssemblySizeInKB、pszCurrentAssemblyPathBuf、cchBuf。
                        const auto info=arg(3);
                        store32(info+4,1); // ASSEMBLYINFO_FLAG_INSTALLED
                        m.store(GuestAddress{info+8},64,0);
                        if(u32(1)&2U){ // QUERYASMINFO_FLAG_GETSIZE
                            std::uint64_t total=0;
                            for(const auto& file:manifest.files){
                                const auto opened=filesystem_.open_reader(utf16_to_utf8(activation::append_path(activation::sxs_assembly_directory(key),file)));
                                if(!opened.error)total+=opened.metadata.size;
                            }
                            m.store(GuestAddress{info+8},64,(total+1023)/1024);
                        }
                        const auto buffer=m.load(GuestAddress{info+16},bits)&mask;
                        const auto count_at=info+16+unit;
                        const auto available=static_cast<std::uint32_t>(m.load(GuestAddress{count_at},32));
                        const auto path=activation::sxs_assembly_directory(key);
                        const auto needed=static_cast<std::uint32_t>(path.size()+1);
                        if(buffer || available){
                            store32(count_at,needed);
                            need(buffer!=0 && available>=needed,e_insufficient);
                            m.write(GuestAddress{buffer},utf16_bytes(path));
                        }
                    }
                }else if(name=="UninstallAssembly"){
                    need(arg(2)!=0,e_invalidarg);check_reference(arg(3));
                    if(arg(4))store32(arg(4),0);
                    const auto id=parse_display(text(arg(2)));need(!id.version.empty(),e_invalidarg);
                    std::u16string key;activation::Manifest manifest;
                    if(!lookup(id,key,manifest)){
                        if(arg(4))store32(arg(4),3); // ALREADY_UNINSTALLED
                        result=s_false;
                    }else{
                        const auto files=manifest.files;
                        (void)co_await remove_tree(activation::sxs_assembly_directory(key),files);
                        if(!co_await remove_file(activation::sxs_manifest_path(key)))result=co_await last_error();
                        else if(arg(4))store32(arg(4),1); // UNINSTALLED
                    }
                }else if(name=="CreateAssemblyCacheItem"){
                    need(arg(3)!=0,e_invalidarg);put_pointer(arg(3),0);
                    std::array<std::uint8_t,8> random{};if(RAND_bytes(random.data(),static_cast<int>(random.size()))!=1)fail(e_outofmemory);
                    std::u16string directory=std::u16string(activation::sxs_root)+u"\\Temp\\";
                    constexpr char16_t digits[]=u"0123456789abcdef";
                    for(const auto b:random){directory+=digits[b>>4];directory+=digits[b&15U];}
                    auto hr=co_await make_parents(directory+u"\\");
                    if(failed(hr))fail(static_cast<std::uint32_t>(hr));
                    Object item;item.kind=Kind::Item;item.item.directory=directory;
                    put_pointer(arg(3),create(std::move(item)));
                }else result=e_notimpl; // CreateAssemblyScavenger
            }else{
                // 快取項目
                need(!o->item.done,e_fail);
                if(name=="CreateStream"){
                    need(arg(5)!=0,e_invalidarg);put_pointer(arg(5),0);
                    auto stream=text(arg(2));std::replace(stream.begin(),stream.end(),u'/',u'\\');
                    need(!stream.empty() && activation::safe_relative(stream),e_invalidarg);
                    const auto format=u32(3);
                    need(format==2 || format==4,e_invalidarg); // STREAM_FORMAT_WIN32_MODULE／WIN32_MANIFEST
                    if(format==4)need(o->item.manifest.empty(),e_invalidarg);
                    const auto directory=o->item.directory;
                    const auto path=activation::append_path(directory,stream);
                    auto hr=co_await make_parents(path);
                    if(failed(hr))fail(static_cast<std::uint32_t>(hr));
                    std::uint64_t p=0;if(const auto error=code_of([&]{p=guest_text(path);}))fail(error);
                    // STGM_CREATE｜STGM_WRITE｜STGM_SHARE_DENY_WRITE。
                    hr=(co_await api("shlwapi.dll","SHCreateStreamOnFileEx",{p,0x1021,0x80,1,0,arg(5)}))&0xffffffffULL;
                    if(failed(hr))fail(static_cast<std::uint32_t>(hr));
                    if(auto* x=find(self,Kind::Item)){
                        x->item.streams.push_back(stream);
                        if(format==4)x->item.manifest=stream;
                    }
                }else if(name=="Commit"){
                    if(arg(2))store32(arg(2),0);
                    need(!o->item.manifest.empty(),e_fail);
                    const auto item=o->item;
                    const auto hr=co_await install(activation::append_path(item.directory,item.manifest),(u32(1)&3U)!=0);
                    if(failed(hr))fail(static_cast<std::uint32_t>(hr));
                    if(auto* x=find(self,Kind::Item))x->item.done=true;
                    (void)co_await remove_tree(item.directory,item.streams);
                    // IASSEMBLYCACHEITEM_COMMIT_DISPOSITION：1 新安裝、2 已更新、3 已存在。
                    if(arg(2))store32(arg(2),hr==s_false?3U:hr==refreshed?2U:1U);
                }else if(name=="AbortItem"){
                    const auto item=o->item;
                    if(auto* x=find(self,Kind::Item))x->item.done=true;
                    (void)co_await remove_tree(item.directory,item.streams);
                }else result=e_notimpl;
            }
        }
    }
    catch(const Failure& f){result=f.code;}
    catch(const MemoryFault&){result=e_pointer;}
    catch(const SecurityDescriptorError& e){result=e.code==2 || e.code==3?(0x80070000U|e.code):sxs_format;}
    catch(const std::bad_alloc&){result=e_outofmemory;}
    catch(const std::exception&){result=e_fail;}
    call.return_to(gs,result);
    co_return std::nullopt;
    });
}
}
