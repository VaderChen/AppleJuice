#include "winrt_string_header.hpp"
#include "x64arm/registry_store.hpp"
#include "x64arm/unicode.hpp"
#include "xaudio_interfaces.hpp"
#include "shell_link_activation.hpp"
#include "ole_package_class.h"
#include <algorithm>

namespace x64arm {
namespace {
constexpr std::uint32_t invalid=0x80070057U,pointer_error=0x80004003U,no_memory=0x8007000eU;
constexpr std::uint32_t not_initialized=0x800401f0U,class_not_registered=0x80040154U,no_interface=0x80004002U;
enum Phase : unsigned { Load,FindFactory,GetFactory,QueryFactory,Activate,ReleaseFactory,FindUnload=10,CanUnload,FreeModule };
enum FactoryOperation : unsigned { GetWinrtFactory,CreateWinrtInstance,GetClassFactory,CreateClassInstance,CreateOleDataCache,CreateEmbeddingHandler };
constexpr unsigned operation_size=160,header_offset=96,class_offset=160;
constexpr WindowsGuid ole_cache_factory_guid=X64ARM_OLE_CACHE_FACTORY_GUID;
std::u16string fold(std::u16string value){for(auto& c:value)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c+32);return value;}
std::uint32_t hresult(std::uint32_t error){return error?0x80070000U|(error&65535U):0x80004005U;}
std::uint64_t method(const GuestMemory& memory,std::uint64_t object,unsigned slot){
    const std::uint8_t bits=memory.execution_mode()==ExecutionMode::X86?32:64;
    const auto table=memory.load(GuestAddress{object},bits),offset=std::uint64_t{slot}*(bits/8U);
    if(!table || table>UINT64_MAX-offset)throw HostCallFault("WinRT vtable 位址不合法");
    return memory.load(GuestAddress{table+offset},bits);
}
std::u16string registry_text(const RegistryValue& value){
    if((value.type!=1 && value.type!=2) || value.bytes.size()%2 || value.bytes.size()>65536)throw std::invalid_argument("WinRT 類別登錄字串不合法");
    std::u16string result;
    for(std::size_t i=0;i<value.bytes.size();i+=2){const auto c=static_cast<char16_t>(value.bytes[i]|(std::uint16_t{value.bytes[i+1]}<<8));if(!c)break;result.push_back(c);}
    return result;
}
}
std::u16string WindowsServices::winrt_string_content(const GuestMemory& memory,std::uint64_t handle) const {
    return winrt_content(memory,winrt_string(memory,handle));
}
void WindowsServices::discard_winrt_operation(GuestState& state,GuestMemory& memory,std::uint64_t scratch){
    if(!scratch)return;
    if(memory.load(GuestAddress{scratch+12},32)){
        const auto module=memory.load(GuestAddress{scratch+16},64);const auto found=runtime_.winrt_modules.find(module);
        if(found!=runtime_.winrt_modules.end() && found->second.active)--found->second.active;
    }
    if(memory.load(GuestAddress{scratch},32)>=FindUnload){
        const auto module=memory.load(GuestAddress{scratch+16},64);const auto found=runtime_.winrt_modules.find(module);
        if(found!=runtime_.winrt_modules.end())found->second.unloading=false;
    }
    (void)free_heap(memory,scratch,state);
}
// 未登錄於 ActivatableClassId 的系統 WinRT 類別由自有客體 DLL 提供（程序自行登錄的工廠與登錄表仍優先）。
// system：網路連線資訊與 HostName／EndpointPair（IP Helper、Winsock）、EAS 裝置資訊（虛擬 SMBIOS）、
// 密碼雜湊與 CryptographicBuffer（CNG）、系統設定類（語系、版本、登錄）、Package 與 ThreadPool（程序執行緒池）、DispatcherQueue（訊息專用視窗）。
static const char16_t* builtin_winrt_module(std::u16string_view class_name){
    static constexpr std::pair<std::u16string_view,const char16_t*> classes[]{
        {u"Windows.Foundation.PropertyValue",u"C:\\Windows\\System32\\applejuice-winrt-foundation.dll"},
        {u"Windows.Storage.Streams.Buffer",u"C:\\Windows\\System32\\applejuice-winrt-streams.dll"},
        {u"Windows.Storage.Streams.InMemoryRandomAccessStream",u"C:\\Windows\\System32\\applejuice-winrt-streams.dll"},
        {u"Windows.Networking.Connectivity.NetworkInformation",u"C:\\Windows\\System32\\applejuice-winrt-system.dll"},
        {u"Windows.Networking.HostName",u"C:\\Windows\\System32\\applejuice-winrt-system.dll"},
        {u"Windows.Networking.EndpointPair",u"C:\\Windows\\System32\\applejuice-winrt-system.dll"},
        {u"Windows.Security.ExchangeActiveSyncProvisioning.EasClientDeviceInformation",u"C:\\Windows\\System32\\applejuice-winrt-system.dll"},
        {u"Windows.Security.Cryptography.Core.HashAlgorithmProvider",u"C:\\Windows\\System32\\applejuice-winrt-system.dll"},
        {u"Windows.Security.Cryptography.Core.HashAlgorithmNames",u"C:\\Windows\\System32\\applejuice-winrt-system.dll"},
        {u"Windows.Security.Cryptography.CryptographicBuffer",u"C:\\Windows\\System32\\applejuice-winrt-system.dll"},
        {u"Windows.System.Profile.AnalyticsInfo",u"C:\\Windows\\System32\\applejuice-winrt-system.dll"},
        {u"Windows.System.UserProfile.GlobalizationPreferences",u"C:\\Windows\\System32\\applejuice-winrt-system.dll"},
        {u"Windows.UI.ViewManagement.AccessibilitySettings",u"C:\\Windows\\System32\\applejuice-winrt-system.dll"},
        {u"Windows.Media.ClosedCaptioning.ClosedCaptionProperties",u"C:\\Windows\\System32\\applejuice-winrt-system.dll"},
        {u"Windows.ApplicationModel.Package",u"C:\\Windows\\System32\\applejuice-winrt-system.dll"},
        {u"Windows.System.Threading.ThreadPool",u"C:\\Windows\\System32\\applejuice-winrt-system.dll"},
        {u"Windows.Media.SpeechSynthesis.SpeechSynthesizer",u"C:\\Windows\\System32\\applejuice-winrt-system.dll"},
        {u"Windows.System.DispatcherQueue",u"C:\\Windows\\System32\\applejuice-winrt-system.dll"},
        {u"Windows.System.DispatcherQueueController",u"C:\\Windows\\System32\\applejuice-winrt-system.dll"},
    };
    for(const auto& [name,module]:classes)if(name==class_name)return module;
    return nullptr;
}
std::optional<std::uint32_t> WindowsServices::invoke_winrt_activation(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const bool activate=service.symbol=="RoActivateInstance";
    const bool create_cache=service.symbol=="CreateDataCache";
    const bool embedding=service.symbol=="OleCreateEmbeddingHelper",handler=embedding || service.symbol=="OleCreateDefaultHandler";
    const auto output=arg(embedding?5:(create_cache || handler)?3:activate?1:2);const std::uint8_t bits=x86_?32:64;
    // 診斷：X64ARM_TRACE_WINRT_ACTIVATION=1 列出類別名稱與立即結果（不關閉常駐路徑；載入 DLL 後的工廠結果另由客體回呼完成）。
    static const bool trace_activation=std::getenv("X64ARM_TRACE_WINRT_ACTIVATION")!=nullptr;
    std::u16string traced_class;
    const auto done=[&](std::uint32_t value){
        if(trace_activation)std::fprintf(stderr,"[winrt_activation] pid=%u api=%.*s class=%s hr=%#x\n",process_id(),static_cast<int>(service.symbol.size()),service.symbol.data(),utf16_to_utf8(traced_class).c_str(),value);
        arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    std::uint64_t scratch=0;
    try{
        if(!output || (!handler && !create_cache && !activate && !arg(1)))return done(pointer_error);
        memory.store(GuestAddress{output},bits,0);
        if(create_cache || handler){
            const auto clsid=arg(handler?0:1),outer=arg(handler?1:0),iid=arg(embedding?4:2);
            if(!clsid || !iid)return done(invalid);
            WindowsGuid requested{};
            memory.read(GuestAddress{iid},requested);
            if(outer && requested!=ole_standard_guid(0))return done(0x80040110U); // CLASS_E_NOAGGREGATION
            const auto path=utf16_bytes(u"C:\\Windows\\System32\\packager.dll");
            const auto path_offset=operation_size+(handler?32U:16U);
            scratch=allocate_heap(memory,path_offset+path.size());
            if(!scratch)return done(no_memory);
            memory.fill(GuestAddress{scratch},0,path_offset);
            memory.store(GuestAddress{scratch+4},32,handler?CreateEmbeddingHandler:CreateOleDataCache);
            memory.store(GuestAddress{scratch+40},64,output);
            memory.store(GuestAddress{scratch+48},64,scratch+path_offset);
            memory.store(GuestAddress{scratch+56},64,outer);
            memory.write(GuestAddress{scratch+64},requested);
            memory.write(GuestAddress{scratch+96},ole_cache_factory_guid);
            memory.write(GuestAddress{scratch+112},ole_cache_factory_guid);
            memory.write(GuestAddress{scratch+128},std::array<std::uint8_t,18>{'D','l','l','G','e','t','C','l','a','s','s','O','b','j','e','c','t',0});
            memory.move(GuestAddress{scratch+class_offset},GuestAddress{clsid},16);
            if(embedding){
                memory.store(GuestAddress{scratch+class_offset+16},64,arg(3));
                memory.store(GuestAddress{scratch+class_offset+24},32,arg(2));
            }
            memory.write(GuestAddress{scratch+path_offset},path);
            return start_activation_module(state,memory,scratch);
        }
        auto apartment=com_apartment(threads_.current);if(!apartment && mta_alive())apartment=0;if(!apartment)return done(not_initialized);
        const auto class_name=winrt_string_content(memory,arg(0));
        if(trace_activation)traced_class=class_name;
        if(class_name.empty() || class_name.size()>32767 || class_name.find(u'\0')!=class_name.npos)return done(invalid);
        std::u16string path;
        // RoRegisterActivationFactories 登錄的程序內工廠優先，不需載入 DLL。
        const auto registered=winrt_class_factories_.find(fold(class_name));
        if(registered==winrt_class_factories_.end()){
            // 系統 WinRT 輸入類別共用既有 DirectInput／XInput 後端；程序自己登錄的工廠仍優先。
            if(const auto result=activate_winrt_gamepad(state,memory,class_name,activate,activate?0:arg(1),output))return done(*result);
            // 與 Reg* 共用持久檔鎖及 WOW64 視圖；不在 guest 回呼期間持有鎖。
            if(!registry_file_.empty() && !runtime_.network.external_io)throw HostCallFault("比較模式不允許持久登錄檔 I/O");
            RegistryTransaction transaction(runtime_.registry,registry_file_);if(transaction.error)return done(hresult(transaction.error));
            initialize_registry_views(runtime_.registry);
            const auto key=registry_view_path(std::u16string(1,2)+u"\\software\\microsoft\\windowsruntime\\activatableclassid\\"+fold(class_name),registry_view(0,x86_));
            const auto found=runtime_.registry.keys.find(key);
            if(found==runtime_.registry.keys.end()){
                const auto builtin=builtin_winrt_module(class_name);if(!builtin)return done(class_not_registered);
                path=builtin;
            }else{
                const auto dll=found->second.find(u"dllpath");if(dll==found->second.end())return done(class_not_registered);
                path=registry_text(dll->second);if(path.empty())return done(class_not_registered);
                if(const auto model=found->second.find(u"threadingmodel");model!=found->second.end()){
                    const auto threading=fold(registry_text(model->second));
                    if(threading!=u"both" && threading!=u"sta" && threading!=u"apartment" && threading!=u"mta" && threading!=u"free")return done(invalid);
                    // 跨 apartment 的 proxy／marshaling 尚未提供；不可直接在錯誤 apartment 執行。
                    if(((threading==u"sta" || threading==u"apartment") && !*apartment) || ((threading==u"mta" || threading==u"free") && *apartment))return done(0x80004001U);
                }
                if(dll->second.type==2){
                    std::u16string expanded;
                    for(std::size_t at=0;at<path.size();){if(path[at]!=u'%'){expanded.push_back(path[at++]);continue;}const auto end=path.find(u'%',at+1);if(end==path.npos){expanded.append(path.substr(at));break;}
                        auto variable=path.substr(at+1,end-at-1);for(auto& c:variable)if(c>=u'a' && c<=u'z')c=static_cast<char16_t>(c-32);
                        const auto value=runtime_.environment.find(variable);expanded.append(value==runtime_.environment.end()?path.substr(at,end-at+1):value->second.second);at=end+1;
                        if(expanded.size()>32767)return done(invalid);}
                    path=std::move(expanded);
                }
            }
        }
        else path=u"";
        const auto class_bytes=utf16_bytes(class_name),path_bytes=utf16_bytes(path);
        const auto path_offset=class_offset+class_bytes.size();scratch=allocate_heap(memory,path_offset+path_bytes.size());if(!scratch)return done(no_memory);
        memory.write(GuestAddress{scratch},std::vector<std::uint8_t>(operation_size));
        memory.store(GuestAddress{scratch+4},32,activate);memory.store(GuestAddress{scratch+40},64,output);
        if(!activate)memory.move(GuestAddress{scratch+64},GuestAddress{arg(1)},16);
        memory.write(GuestAddress{scratch+class_offset},class_bytes);memory.write(GuestAddress{scratch+path_offset},path_bytes);
        memory.store(GuestAddress{scratch+48},64,scratch+path_offset);
        winrt_header::write(memory,scratch+header_offset,scratch+class_offset,static_cast<std::uint32_t>(class_name.size()),true);
        memory.write(GuestAddress{scratch+128},std::array<std::uint8_t,24>{'D','l','l','G','e','t','A','c','t','i','v','a','t','i','o','n','F','a','c','t','o','r','y',0});
        if(registered!=winrt_class_factories_.end()){
            memory.store(GuestAddress{scratch},32,GetFactory);memory.store(GuestAddress{scratch+80},bits,0);
            start_callbacks(state,memory,{{registered->second.first,{scratch+header_offset,scratch+80}}},Continuation::WinrtOperation,scratch);return std::nullopt;
        }
        return start_activation_module(state,memory,scratch);
    }catch(const MemoryFault&){if(scratch)discard_winrt_operation(state,memory,scratch);return done(pointer_error);}
    catch(const std::invalid_argument&){if(scratch)discard_winrt_operation(state,memory,scratch);return done(invalid);}
    catch(const std::bad_alloc&){if(scratch)discard_winrt_operation(state,memory,scratch);return done(no_memory);}
}
std::optional<std::uint32_t> WindowsServices::start_activation_module(GuestState& state,GuestMemory& memory,std::uint64_t scratch){
        // COM 與 WinRT 持有同一組 DLL lease；重入中的 activation 不得被 CoFreeUnusedLibraries 卸載。
        const auto path_pointer=memory.load(GuestAddress{scratch+48},64);
        const auto canonical=fold(read_utf16(memory,GuestAddress{path_pointer}));
        for(auto& [module,record]:runtime_.winrt_modules)if((record.path==canonical || record.aliases.contains(canonical)) && !record.unloading && module_image(module)){
            memory.store(GuestAddress{scratch},32,FindFactory);memory.store(GuestAddress{scratch+16},64,module);memory.store(GuestAddress{scratch+12},32,1);++record.active;
            start_callbacks(state,memory,{{resolve("kernel32.dll","GetProcAddress").value,{module,scratch+128}}},Continuation::WinrtOperation,scratch);
            return std::nullopt;
        }
        memory.store(GuestAddress{scratch},32,Load);
        start_callbacks(state,memory,{{resolve("kernel32.dll","LoadLibraryExW").value,{path_pointer,0,0}}},Continuation::WinrtOperation,scratch);return std::nullopt;
}
bool WindowsServices::begin_inproc_com(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    // 已實作的 XAudio2 系統類別走內建工廠；不採用 C 槽既有的再散布二進位。
    // 程序自己 CoRegisterClassObject 的工廠仍由上層先處理。
    if(xaudio::is_class(memory,WindowsCall(state,memory,service)(0)))return false;
    const WindowsCall arg(state,memory,service);const bool create=service.symbol=="CoCreateInstance";
    const auto done=[&](std::uint32_t value){arg.return_to(state,value);return true;};
    std::uint64_t scratch=0;
    try{
        std::array<std::uint8_t,16> clsid{};memory.read(GuestAddress{arg(0)},clsid);
        constexpr std::array order{3U,2U,1U,0U,5U,4U,7U,6U,8U,9U,10U,11U,12U,13U,14U,15U};
        constexpr std::u16string_view hex=u"0123456789abcdef";std::u16string key=u"\\clsid\\{";
        for(unsigned n=0;n<16;++n){if(n==4 || n==6 || n==8 || n==10)key+=u'-';const auto byte=clsid[order[n]];key+=hex[byte>>4];key+=hex[byte&15];}key+=u"}\\inprocserver32";
        std::u16string path,threading;std::uint32_t path_type=0;
        {
            if(!registry_file_.empty() && !runtime_.network.external_io)throw HostCallFault("比較模式不允許持久登錄檔 I/O");
            RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);if(transaction.error)return done(0x80040150U);
            // 現有 HKCR 儲存別名與 HKCU／HKLM Classes 使用相同 WOW64 轉向。
            for(const auto& root:{std::u16string(1,1)+u"\\software\\classes",std::u16string(1,0),std::u16string(1,2)+u"\\software\\classes"}){
                const auto found=runtime_.registry.keys.find(registry_view_path(root+key,registry_view(0,x86_)));
                if(found==runtime_.registry.keys.end())continue;
                const auto value=found->second.find(u"");if(value==found->second.end())return done(class_not_registered);
                path=registry_text(value->second);path_type=value->second.type;
                if(const auto model=found->second.find(u"threadingmodel");model!=found->second.end())threading=fold(registry_text(model->second));
                break;
            }
        }
        if(!path_type && clsid==shell_link_activation::class_id) {
            path=shell_link_activation::module_path;
            threading=u"both";
            path_type=1;
        }
        constexpr auto package_id=ole_standard_guid(X64ARM_OLE_PACKAGE_CLASS);
        const bool picture=clsid==ole_standard_guid(X64ARM_OLE_STATIC_WMF_CLASS) ||
            clsid==ole_standard_guid(X64ARM_OLE_STATIC_DIB_CLASS) ||
            clsid==ole_standard_guid(X64ARM_OLE_STATIC_EMF_CLASS);
        const bool link=clsid==ole_standard_guid(X64ARM_OLE_LINK_CLASS);
        if(!path_type && (clsid==package_id || picture || link)){
            path=u"C:\\Windows\\System32\\packager.dll";
            threading=picture || link?u"both":u"apartment";
            path_type=1;
        }
        if(!path_type)return false; // 未登錄時繼續原有內建 COM 工廠。
        if(path.empty())return done(class_not_registered);
        // 未初始化 COM 的執行緒在 MTA 存在時屬於隱含 MTA（CoIncrementMTAUsage 或其他 MTA 執行緒），可直接啟用元件。
        auto apartment=com_apartment(threads_.current);if(!apartment && mta_alive())apartment=0;if(!apartment)return done(not_initialized);
        const auto context=static_cast<std::uint32_t>(arg(create?2:1));if(!context)return done(invalid);
        if(!(context&1U))return done(class_not_registered);
        if(!create && arg(2))return done(0x80004001U);
        // 與既有 WinRT 載入器相同：跨 apartment／Neutral 尚需 proxy，不直接在錯誤執行緒呼叫。
        if(threading!=u"both" && threading!=u"free" && threading!=u"apartment" && !threading.empty())return done(0x80004001U);
        if((threading==u"free" && *apartment) || ((threading.empty() || threading==u"apartment") && !*apartment))return done(0x80004001U);
        if(path_type==2){
            std::u16string expanded;
            for(std::size_t at=0;at<path.size();){if(path[at]!=u'%'){expanded.push_back(path[at++]);continue;}const auto end=path.find(u'%',at+1);if(end==path.npos){expanded.append(path.substr(at));break;}
                auto variable=path.substr(at+1,end-at-1);for(auto& c:variable)if(c>=u'a' && c<=u'z')c=static_cast<char16_t>(c-32);
                const auto value=runtime_.environment.find(variable);expanded.append(value==runtime_.environment.end()?path.substr(at,end-at+1):value->second.second);at=end+1;}
            path=std::move(expanded);
        }
        if(path.size()>32767)return done(invalid);
        const auto bytes=utf16_bytes(path);scratch=allocate_heap(memory,operation_size+bytes.size());if(!scratch)return done(no_memory);
        memory.write(GuestAddress{scratch},std::vector<std::uint8_t>(operation_size));memory.store(GuestAddress{scratch+4},32,create?3:2);
        memory.store(GuestAddress{scratch+40},64,arg(4));memory.store(GuestAddress{scratch+48},64,scratch+operation_size);memory.store(GuestAddress{scratch+56},64,create?arg(1):0);
        memory.move(GuestAddress{scratch+64},GuestAddress{arg(3)},16);memory.write(GuestAddress{scratch+96},clsid);
        memory.write(GuestAddress{scratch+112},std::array<std::uint8_t,16>{1,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46});
        memory.write(GuestAddress{scratch+128},std::array<std::uint8_t,18>{'D','l','l','G','e','t','C','l','a','s','s','O','b','j','e','c','t',0});memory.write(GuestAddress{scratch+operation_size},bytes);
        (void)start_activation_module(state,memory,scratch);return true;
    }catch(const MemoryFault&){if(scratch)discard_winrt_operation(state,memory,scratch);return done(pointer_error);}
    catch(const std::invalid_argument&){if(scratch)discard_winrt_operation(state,memory,scratch);return done(invalid);}
    catch(const std::bad_alloc&){if(scratch)discard_winrt_operation(state,memory,scratch);return done(no_memory);}
}
std::optional<std::uint32_t> WindowsServices::resume_winrt_operation(GuestState& state,GuestMemory& memory,std::uint64_t scratch,std::uint64_t value){
    const auto read=[&](unsigned offset,std::uint8_t bits=64){return memory.load(GuestAddress{scratch+offset},bits);};
    const auto put=[&](unsigned offset,std::uint64_t number,std::uint8_t bits=64){memory.store(GuestAddress{scratch+offset},bits,number);};
    const std::uint8_t bits=x86_?32:64;const auto phase=static_cast<unsigned>(read(0,32));
    const auto finish=[&](std::uint32_t result){
        if(static const bool trace=std::getenv("X64ARM_TRACE_WINRT_ACTIVATION")!=nullptr;trace && phase<FindUnload){
            std::string module;try{module=utf16_to_utf8(read_utf16(memory,GuestAddress{read(48)}));}catch(const MemoryFault&){}
            std::fprintf(stderr,"[winrt_activation] pid=%u resume kind=%u phase=%u module=%s hr=%#x\n",process_id(),static_cast<unsigned>(read(4,32)),phase,module.c_str(),result);}
        discard_winrt_operation(state,memory,scratch);complete_call(state,memory,result);return std::optional<std::uint32_t>{};};
    const auto call=[&](unsigned next,std::uint64_t target,std::vector<std::uint64_t> arguments){put(0,next,32);start_callbacks(state,memory,{{target,std::move(arguments)}},Continuation::WinrtOperation,scratch);return std::optional<std::uint32_t>{};};
    if(phase==Load){
        if(!value)return finish(read(4,32)>=2?(last_error_==126?0x800401f8U:last_error_==193?0x800401f9U:hresult(last_error_)):hresult(last_error_));put(16,value);
        auto [entry,inserted]=runtime_.winrt_modules.try_emplace(value,WinrtModule{fold(read_utf16(memory,GuestAddress{read(48)}))});
        if(!inserted)++entry->second.references;
        entry->second.aliases.insert(fold(read_utf16(memory,GuestAddress{read(48)})));
        ++entry->second.active;put(12,1,32);
        return call(FindFactory,resolve("kernel32.dll","GetProcAddress").value,{value,scratch+128});
    }
    if(phase==FindFactory){
        if(!value)return finish(read(4,32)>=2?0x800401f9U:hresult(last_error_));put(80,0,bits);
        if(read(4,32)>=GetClassFactory)
            return call(GetFactory,value,{scratch+96,scratch+(read(4,32)==GetClassFactory?64:112),scratch+80});
        return call(GetFactory,value,{scratch+header_offset,scratch+80});
    }
    if(phase==GetFactory){
        if(static_cast<std::uint32_t>(value)&0x80000000U)return finish(static_cast<std::uint32_t>(value));
        const auto factory=read(80,bits);if(!factory)return finish(no_interface);put(24,factory);put(88,0,bits);
        if(read(4,32)==GetClassFactory){memory.store(GuestAddress{read(40)},bits,factory);return finish(0);}
        if(read(4,32)==CreateClassInstance)return call(Activate,method(memory,factory,3),{factory,read(56),scratch+64,scratch+88});
        if(read(4,32)==CreateOleDataCache)
            return call(Activate,method(memory,factory,3),{factory,read(56),scratch+operation_size,scratch+64,scratch+88});
        if(read(4,32)==CreateEmbeddingHandler)
            return call(Activate,method(memory,factory,4),{factory,read(56),scratch+class_offset,read(class_offset+24,32),
                read(class_offset+16),scratch+64,scratch+88});
        if(read(4,32))return call(Activate,method(memory,factory,6),{factory,scratch+88});
        return call(QueryFactory,method(memory,factory,0),{factory,scratch+64,scratch+88});
    }
    if(phase==QueryFactory || phase==Activate){
        auto result=static_cast<std::uint32_t>(value);if(!(result&0x80000000U) && !read(88,bits))result=no_interface;
        put(32,result,32);return call(ReleaseFactory,method(memory,read(24),2),{read(24)});
    }
    if(phase==ReleaseFactory){const auto result=static_cast<std::uint32_t>(read(32,32));if(!(result&0x80000000U))memory.store(GuestAddress{read(40)},bits,read(88,bits));return finish(result);}
    const auto next_unload=[&]()->std::optional<std::uint32_t>{
        if(const auto current=runtime_.winrt_modules.find(read(16));current!=runtime_.winrt_modules.end())current->second.unloading=false;
        auto index=static_cast<std::uint32_t>(read(8,32));const auto count=static_cast<std::uint32_t>(read(4,32));
        while(++index<count){put(8,index,32);const auto module=read(operation_size+index*8);const auto found=runtime_.winrt_modules.find(module);
            if(found==runtime_.winrt_modules.end() || found->second.active || found->second.unloading)continue;
            found->second.unloading=true;put(16,module);return call(FindUnload,resolve("kernel32.dll","GetProcAddress").value,{module,scratch+128});
        }
        return finish(0);
    };
    if(phase==FindUnload){if(!value)return next_unload();return call(CanUnload,value,{});}
    if(phase==CanUnload){if(static_cast<std::uint32_t>(value)!=0)return next_unload();return call(FreeModule,resolve("kernel32.dll","FreeLibrary").value,{read(16)});}
    if(phase==FreeModule){
        const auto found=runtime_.winrt_modules.find(read(16));
        if(found!=runtime_.winrt_modules.end() && value){if(--found->second.references)return call(FreeModule,resolve("kernel32.dll","FreeLibrary").value,{read(16)});runtime_.winrt_modules.erase(found);}
        return next_unload();
    }
    throw HostCallFault("WinRT 啟用回呼狀態不合法");
}
std::optional<std::uint32_t> WindowsServices::release_unused_winrt_modules(GuestState& state,GuestMemory& memory){
    std::vector<std::uint64_t> modules;
    for(const auto& [module,record]:runtime_.winrt_modules)if(!record.active && !record.unloading)modules.push_back(module);
    if(modules.empty()){complete_call(state,memory,0);return std::nullopt;}
    const auto scratch=allocate_heap(memory,operation_size+modules.size()*8);
    if(!scratch){complete_call(state,memory,0);return std::nullopt;}
    memory.write(GuestAddress{scratch},std::vector<std::uint8_t>(operation_size));memory.store(GuestAddress{scratch},32,FindUnload);memory.store(GuestAddress{scratch+4},32,modules.size());memory.store(GuestAddress{scratch+16},64,modules.front());
    for(std::size_t i=0;i<modules.size();++i)memory.store(GuestAddress{scratch+operation_size+i*8},64,modules[i]);
    memory.write(GuestAddress{scratch+128},std::array<std::uint8_t,16>{'D','l','l','C','a','n','U','n','l','o','a','d','N','o','w',0});runtime_.winrt_modules.at(modules.front()).unloading=true;
    start_callbacks(state,memory,{{resolve("kernel32.dll","GetProcAddress").value,{modules.front(),scratch+128}}},Continuation::WinrtOperation,scratch);return std::nullopt;
}
}
