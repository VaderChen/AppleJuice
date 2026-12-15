// sti.dll（Still Image）：StiCreateInstance（＝W）／StiCreateInstanceA／W、CoCreateInstance／CoGetClassObject(CLSID_Sti)
// 與 DllGetClassObject／DllCanUnloadNow 的 IClassFactory，以及 IStillImageW／IStillImageA。
// - COM 啟用只登錄為 in-process 類別：dwClsContext 須含 CLSCTX_INPROC_SERVER，執行緒須已初始化 COM。
// - 裝置清單：沙箱沒有 Still Image 核心驅動程式（掃描器與相機的低階 USB／SCSI 存取），GetDeviceList 回 0 個裝置；
//   以裝置名稱操作的方法（GetDeviceInfo、CreateDevice、裝置值、通知、LaunchApplicationForDevice、SetupDeviceParameters）
//   回 STIERR_INVALID_DEVICE_NAME。
// - 啟動資訊：STI 以「/StiDevice:<內部名稱> /StiEvent:<事件 GUID>」命令列啟動應用程式；GetSTILaunchInformation 解析
//   目前程序的命令列，沒有這些引數時回 STIERR_GENERIC。
// - 啟動登錄：RegisterLaunchApplication／UnregisterLaunchApplication 寫入或刪除
//   HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\StillImage\Registered Applications 的值（名稱＝應用程式、資料＝命令列）。
// - WriteToErrorLog：以 UTF-16LE 附加一行到 C:\Windows\sti_trace.log（類型：資訊／警告／錯誤）。
// - IStillImageW 與 IStillImageA 是同一物件的兩個介面（A 版字串依程序 ANSI 碼頁轉換）。
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "ansi_codepage.hpp"
#include "sti_interfaces.hpp"
#include "service_callback_task.hpp"
#include <algorithm>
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
struct Failure {std::uint32_t code;};
[[noreturn]] void fail(std::uint32_t code){throw Failure{code};}
void need(bool ok,std::uint32_t code){if(!ok)fail(code);}
constexpr std::uint32_t e_invalidarg=0x80070057U,e_outofmemory=0x8007000EU,e_pointer=0x80004003U,e_nointerface=0x80004002U,
    e_fail=0x80004005U,e_notimpl=0x80004001U,class_e_noaggregation=0x80040110U,regdb_e_classnotreg=0x80040154U,
    class_e_classnotavailable=0x80040111U,co_e_notinitialized=0x800401F0U,s_false=1;
constexpr std::uint32_t stierr_old_version=0x8007047EU,stierr_not_initialized=0x80070015U,stierr_invalid_device_name=0x8007007BU;
constexpr std::uint32_t version_min=2,name_length=128;
constexpr std::string_view families[]{"internal-sti-w","internal-sti-a"},factory_family="internal-sti-factory";
constexpr char16_t launch_key[]=u"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\StillImage\\Registered Applications";
constexpr char16_t log_path[]=u"C:\\Windows\\sti_trace.log";
struct Object {std::uint32_t refs{1};bool initialized{},factory{};};
char16_t fold(char16_t c){return c>=u'A' && c<=u'Z'?static_cast<char16_t>(c-u'A'+u'a'):c;}
// 命令列中「/名稱:值」的值（不分大小寫；值到空白為止，可加雙引號）。
std::optional<std::u16string> switch_value(std::u16string_view line,std::u16string_view name){
    for(std::size_t at=0;at<line.size();++at){
        if(line[at]!=u'/' && line[at]!=u'-')continue;
        if(at>0 && line[at-1]!=u' ' && line[at-1]!=u'\t')continue;
        if(line.size()-at-1<name.size()+1)break;
        bool same=true;for(std::size_t i=0;i<name.size();++i)same=same && fold(line[at+1+i])==fold(name[i]);
        if(!same || line[at+1+name.size()]!=u':')continue;
        auto rest=line.substr(at+2+name.size());
        if(!rest.empty() && rest.front()==u'"'){rest.remove_prefix(1);return std::u16string(rest.substr(0,rest.find(u'"')));}
        return std::u16string(rest.substr(0,rest.find_first_of(u" \t")));
    }
    return std::nullopt;
}
}

struct StiState {std::map<std::uint64_t,Object> objects;std::map<std::string,std::uint64_t,std::less<>> vtables;std::uint32_t locks{};};

std::span<const WindowsServiceDescriptor> sti_service_descriptors(){
    static const std::vector<WindowsServiceDescriptor> rows=[]{
        std::vector<WindowsServiceDescriptor> r{{"sti.dll","StiCreateInstanceW",4,0,0,2},{"sti.dll","StiCreateInstanceA",4,0,0,2},
            {"sti.dll","StiCreateInstance",4,0,0,2},{"sti.dll","DllGetClassObject",3},{"sti.dll","DllCanUnloadNow",0},
            {factory_family,"QueryInterface",3},{factory_family,"AddRef",1},{factory_family,"Release",1},
            {factory_family,"CreateInstance",4},{factory_family,"LockServer",2,0,0,2}};
        for(const auto f:families){
            r.push_back({f,"QueryInterface",3});r.push_back({f,"AddRef",1});r.push_back({f,"Release",1});
            r.push_back({f,"Initialize",3,0,0,4});r.push_back({f,"GetDeviceList",5,0,0,6});r.push_back({f,"GetDeviceInfo",3});
            r.push_back({f,"CreateDevice",5,0,0,4});r.push_back({f,"GetDeviceValue",6});r.push_back({f,"SetDeviceValue",6,0,0,0x28});
            r.push_back({f,"GetSTILaunchInformation",4});r.push_back({f,"RegisterLaunchApplication",3});r.push_back({f,"UnregisterLaunchApplication",2});
            r.push_back({f,"EnableHwNotifications",3,0,0,4});r.push_back({f,"GetHwNotificationState",3});r.push_back({f,"RefreshDeviceBus",2});
            r.push_back({f,"LaunchApplicationForDevice",4});r.push_back({f,"SetupDeviceParameters",2});r.push_back({f,"WriteToErrorLog",3,0,0,2});
        }
        return r;
    }();
    return rows;
}

std::optional<std::uint32_t> WindowsServices::invoke_sti(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(!sti_)sti_=std::make_shared<StiState>();
    return nested_continuation(state,memory,service.symbol,[this,service](GuestState& gs,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
    const WindowsCall call(gs,m,service);
    const std::string_view family=service.family,name=service.symbol;
    std::vector<std::uint64_t> a;for(unsigned i=0;i<service.arguments;++i)a.push_back(call(i));
    const auto arg=[&](unsigned i){return i<a.size()?a[i]:0;};
    const auto keep=sti_;auto& s=*keep;
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const std::uint64_t mask=x86_?0xFFFFFFFFULL:~0ULL;
    const auto u32=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
    const auto store32=[&](std::uint64_t p,std::uint32_t v){m.store(GuestAddress{p},32,v);};
    const auto put_pointer=[&](std::uint64_t p,std::uint64_t v){m.store(GuestAddress{p},bits,v);};
    const auto code_of=[&](auto&& body)->std::uint32_t{
        try{body();return 0;}
        catch(const Failure& f){return f.code;}
        catch(const MemoryFault&){return e_pointer;}
        catch(const std::bad_alloc&){return e_outofmemory;}
        catch(const std::exception&){return e_fail;}
    };
    const bool ansi=family==families[1] || name=="StiCreateInstanceA";
    const sti::Guid iid_unknown{0,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46},iid_class_factory{1,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
    // 客體字串：W 版 UTF-16、A 版依 ANSI 碼頁。
    const auto read_text=[&](std::uint64_t p)->std::u16string{
        if(!p)return {};
        if(!ansi)return read_utf16(m,GuestAddress{p},32767);
        std::string bytes;
        for(std::uint64_t i=0;i<32767;++i){const auto c=static_cast<char>(m.load(GuestAddress{p+i},8));if(!c)break;bytes.push_back(c);}
        return ansi_to_utf16(bytes);
    };
    // 寫入固定大小的字元緩衝（含結尾 NUL，過長截斷）。
    const auto write_text=[&](std::uint64_t p,std::u16string_view text,std::size_t capacity){
        if(!p || !capacity)return;
        if(ansi){
            auto bytes=utf16_to_ansi(text);
            bytes.resize(std::min(bytes.size(),ansi_prefix_length(bytes,capacity-1)));
            bytes.push_back('\0');m.write(GuestAddress{p},std::span(reinterpret_cast<const std::uint8_t*>(bytes.data()),bytes.size()));
        }else{
            std::u16string value(text.substr(0,capacity-1));
            m.write(GuestAddress{p},utf16_bytes(value));
        }
    };
    const auto vtable=[&](std::string_view f)->std::uint64_t{
        if(const auto found=s.vtables.find(f);found!=s.vtables.end())return found->second;
        std::vector<std::string_view> methods;for(const auto& row:sti_service_descriptors())if(row.family==f)methods.push_back(row.symbol);
        const auto table=runtime_allocate(m,std::vector<std::uint8_t>(methods.size()*unit,0));need(table!=0,e_outofmemory);
        for(std::size_t i=0;i<methods.size();++i)m.store(GuestAddress{table+i*unit},bits,resolve(f,methods[i]).value);
        s.vtables.emplace(std::string(f),table);return table;
    };
    const auto create=[&](bool initialized)->std::uint64_t{
        need(s.objects.size()<4096,e_outofmemory);
        const auto w=vtable(families[0]),narrow=vtable(families[1]);
        const auto block=allocate_heap(m,2U*unit);need(block!=0,e_outofmemory);
        m.store(GuestAddress{block},bits,w);m.store(GuestAddress{block+unit},bits,narrow);
        Object o;o.initialized=initialized;s.objects.emplace(block,o);return block;
    };
    const auto create_factory=[&]()->std::uint64_t{
        need(s.objects.size()<4096,e_outofmemory);
        const auto table=vtable(factory_family);
        const auto block=allocate_heap(m,unit);need(block!=0,e_outofmemory);
        m.store(GuestAddress{block},bits,table);Object o;o.factory=true;s.objects.emplace(block,o);return block;
    };
    // IStillImage 物件：依 riid 交出 W 或 A 介面（呼叫端須以 Initialize 初始化）。
    const auto create_for=[&](std::uint64_t iid_at,std::uint64_t out_at){
        sti::Guid iid{};m.read(GuestAddress{iid_at},iid);
        need(iid==iid_unknown || iid==sti::iid_still_image_w || iid==sti::iid_still_image_a,e_nointerface);
        const auto block=create(false);
        put_pointer(out_at,block+(iid==sti::iid_still_image_a?unit:0U));
    };
    const auto give_factory=[&](std::uint64_t iid_at,std::uint64_t out_at){
        sti::Guid iid{};m.read(GuestAddress{iid_at},iid);
        need(iid==iid_unknown || iid==iid_class_factory,e_nointerface);
        put_pointer(out_at,create_factory());
    };
    const auto release_object=[&](std::uint64_t block)->std::uint32_t{
        const auto found=s.objects.find(block);if(found==s.objects.end())return 0;
        if(--found->second.refs)return found->second.refs;
        s.objects.erase(found);(void)free_heap(m,block,gs);return 0;
    };
    const auto check_version=[&](std::uint32_t version){need((version&0x00ffffffU)>=version_min,stierr_old_version);};
    const auto api=[&](std::string_view f,std::string_view symbol,std::vector<std::uint64_t> args)->Task{
        co_return co_await service_callback::call_value(resolve(f,symbol).value,std::move(args));
    };
    // 客體暫存字串（UTF-16），呼叫結束時釋放。
    std::vector<std::uint64_t> temporaries;
    struct Guard {std::function<void()> release;~Guard(){release();}} guard{[&]{for(const auto p:temporaries)(void)free_heap(m,p,gs);}};
    const auto guest_text=[&](std::u16string_view text)->std::uint64_t{
        const auto bytes=utf16_bytes(text);
        const auto p=allocate_heap(m,bytes.size());need(p!=0,e_outofmemory);
        temporaries.push_back(p);m.write(GuestAddress{p},bytes);return p;
    };
    const auto win32=[](std::uint64_t error)->std::uint32_t{
        const auto e=static_cast<std::uint32_t>(error);return e==0?0U:(e&0x80000000U)?e:(0x80070000U|(e&0xffffU));
    };
    const std::uint64_t hklm=x86_?0x80000002ULL:0xFFFFFFFF80000002ULL;

    std::uint64_t result=0;
    try{
        if(name=="StiCreateInstanceW" || name=="StiCreateInstanceA" || name=="StiCreateInstance"){
            need(arg(2)!=0,e_pointer);put_pointer(arg(2),0);
            need(arg(3)==0,class_e_noaggregation);
            check_version(u32(1));
            const auto block=create(true);
            put_pointer(arg(2),block+(name=="StiCreateInstanceA"?unit:0U));
        }else if(name=="CoCreateInstance" || name=="CoGetClassObject"){
            // CLSID_Sti 的啟用（由 ole32 的內建類別分派進入）：in-process 類別，執行緒須已初始化 COM。
            // CoCreateInstance(rclsid, outer, ctx, riid, ppv)／CoGetClassObject(rclsid, ctx, info, riid, ppv)
            const bool creating=name=="CoCreateInstance";
            need(arg(4)!=0,e_pointer);put_pointer(arg(4),0);need(arg(3)!=0,e_invalidarg);
            need(com_apartment(threads_.current).has_value() || mta_alive(),co_e_notinitialized);
            need((u32(creating?2:1)&1U)!=0,regdb_e_classnotreg);
            if(creating){need(arg(1)==0,class_e_noaggregation);create_for(arg(3),arg(4));}
            else give_factory(arg(3),arg(4));
        }else if(name=="DllGetClassObject"){
            need(arg(2)!=0,e_pointer);put_pointer(arg(2),0);need(arg(0)!=0 && arg(1)!=0,e_invalidarg);
            need(sti::is_class(m,arg(0)),class_e_classnotavailable);
            give_factory(arg(1),arg(2));
        }else if(name=="DllCanUnloadNow"){
            result=s.objects.empty() && !s.locks?0U:s_false;
        }else if(family==factory_family){
            const auto found=s.objects.find(arg(0));need(found!=s.objects.end() && found->second.factory,e_pointer);
            if(name=="QueryInterface"){
                need(arg(2)!=0,e_pointer);put_pointer(arg(2),0);
                sti::Guid iid{};m.read(GuestAddress{arg(1)},iid);
                need(iid==iid_unknown || iid==iid_class_factory,e_nointerface);
                ++found->second.refs;put_pointer(arg(2),arg(0));
            }else if(name=="AddRef")result=++found->second.refs;
            else if(name=="Release")result=release_object(arg(0));
            else if(name=="CreateInstance"){
                need(arg(3)!=0,e_pointer);put_pointer(arg(3),0);need(arg(1)==0,class_e_noaggregation);need(arg(2)!=0,e_invalidarg);
                create_for(arg(2),arg(3));
            }else{if(u32(1))++s.locks;else if(s.locks)--s.locks;}
        }else{
            const unsigned k=family==families[1]?1U:0U;
            const auto self=arg(0)-std::uint64_t{k}*unit;
            const auto found=s.objects.find(self);need(found!=s.objects.end() && !found->second.factory,e_pointer);
            auto& o=found->second;
            if(name=="QueryInterface"){
                need(arg(2)!=0,e_pointer);put_pointer(arg(2),0);
                sti::Guid iid{};m.read(GuestAddress{arg(1)},iid);
                const bool unknown=iid==sti::Guid{0,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
                if(unknown || iid==sti::iid_still_image_w){++o.refs;put_pointer(arg(2),self);}
                else if(iid==sti::iid_still_image_a){++o.refs;put_pointer(arg(2),self+unit);}
                else fail(e_nointerface);
            }else if(name=="AddRef")result=++o.refs;
            else if(name=="Release")result=release_object(self);
            else if(name=="Initialize"){check_version(u32(2));o.initialized=true;}
            else{
                need(o.initialized,stierr_not_initialized);
                const auto device_name=[&](std::uint64_t p){need(p!=0,e_invalidarg);(void)read_text(p);fail(stierr_invalid_device_name);};
                if(name=="GetDeviceList"){
                    need(arg(3)!=0 && arg(4)!=0,e_invalidarg);need(u32(1)<=3,e_invalidarg);
                    // 沒有 Still Image 裝置：0 個項目、沒有緩衝（呼叫端以 LocalFree 釋放非 NULL 緩衝）。
                    store32(arg(3),0);put_pointer(arg(4),0);
                }else if(name=="GetDeviceInfo"){
                    need(arg(2)!=0,e_invalidarg);put_pointer(arg(2),0);device_name(arg(1));
                }else if(name=="CreateDevice"){
                    need(arg(3)!=0,e_invalidarg);put_pointer(arg(3),0);need(arg(4)==0,class_e_noaggregation);device_name(arg(1));
                }else if(name=="GetDeviceValue" || name=="SetDeviceValue" || name=="EnableHwNotifications" || name=="GetHwNotificationState"
                       || name=="RefreshDeviceBus" || name=="LaunchApplicationForDevice"){
                    device_name(arg(1));
                }else if(name=="SetupDeviceParameters"){
                    need(arg(1)!=0,e_invalidarg);
                    // STI_DEVICE_INFORMATION：dwSize、DeviceType 之後是 szDeviceInternalName。
                    (void)read_text(arg(1)+8);fail(stierr_invalid_device_name);
                }else if(name=="GetSTILaunchInformation"){
                    need(arg(1)!=0 && arg(3)!=0,e_invalidarg);
                    const auto line_at=(co_await api("kernel32.dll","GetCommandLineW",{}))&mask;
                    std::u16string line;
                    if(const auto error=code_of([&]{if(line_at)line=read_utf16(m,GuestAddress{line_at},32767);}))fail(error);
                    const auto device=switch_value(line,u"StiDevice"),event=switch_value(line,u"StiEvent");
                    if(!device || !event || device->empty())fail(e_fail);
                    write_text(arg(1),*device,name_length);
                    if(arg(2))store32(arg(2),0);
                    write_text(arg(3),*event,64);
                }else if(name=="RegisterLaunchApplication" || name=="UnregisterLaunchApplication"){
                    const bool add=name=="RegisterLaunchApplication";
                    need(arg(1)!=0 && (!add || arg(2)!=0),e_invalidarg);
                    const auto application=read_text(arg(1));need(!application.empty(),e_invalidarg);
                    std::uint64_t key=0,value=0,data=0,size=0;
                    if(const auto error=code_of([&]{
                        key=guest_text(launch_key);value=guest_text(application);
                        if(add){const auto command=read_text(arg(2));data=guest_text(command);size=(command.size()+1)*2;}
                    }))fail(error);
                    const auto error=add?co_await api("advapi32.dll","RegSetKeyValueW",{hklm,key,value,1,data,size})
                                        :co_await api("advapi32.dll","RegDeleteKeyValueW",{hklm,key,value});
                    result=win32(error);
                }else if(name=="WriteToErrorLog"){
                    need(arg(2)!=0,e_invalidarg);
                    const auto type=u32(1);
                    const std::u16string label=type&4U?u"錯誤":type&2U?u"警告":u"資訊";
                    std::u16string line=label+u": "+read_text(arg(2))+u"\r\n";
                    std::uint64_t path=0,text=0;
                    if(const auto error=code_of([&]{path=guest_text(log_path);text=guest_text(line);}))fail(error);
                    // FILE_APPEND_DATA、共用讀寫、OPEN_ALWAYS；新檔先寫 UTF-16LE BOM。
                    const auto file=(co_await api("kernel32.dll","CreateFileW",{path,4,3,0,4,0x80,0}))&mask;
                    if(file==mask)result=win32(co_await api("kernel32.dll","GetLastError",{}));
                    else{
                        const auto existed=co_await api("kernel32.dll","GetLastError",{})==183;
                        std::uint64_t written=0;
                        if(const auto error=code_of([&]{written=allocate_heap(m,8);need(written!=0,e_outofmemory);temporaries.push_back(written);}))result=error;
                        else{
                            if(!existed){
                                std::uint64_t bom=0;
                                if(!code_of([&]{bom=guest_text(u"\xFEFF");}))(void)co_await api("kernel32.dll","WriteFile",{file,bom,2,written,0});
                            }
                            if(!co_await api("kernel32.dll","WriteFile",{file,text,line.size()*2,written,0}))result=win32(co_await api("kernel32.dll","GetLastError",{}));
                        }
                        (void)co_await api("kernel32.dll","CloseHandle",{file});
                    }
                }else result=e_notimpl;
            }
        }
    }
    catch(const Failure& f){result=f.code;}
    catch(const MemoryFault&){result=e_pointer;}
    catch(const std::bad_alloc&){result=e_outofmemory;}
    catch(const std::exception&){result=e_fail;}
    call.return_to(gs,result);
    co_return std::nullopt;
    });
}
}
