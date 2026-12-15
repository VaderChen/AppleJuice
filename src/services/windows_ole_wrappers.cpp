// ole32 包裝函式（以既有 COM 啟動、持續化與資料物件服務轉接；combase 同名入口在 builtin_export_aliases.hpp 轉到這裡）：
// - CoCreateInstanceFromApp：與 CoCreateInstanceEx 相同（保留參數取代 COSERVERINFO，只做本機啟動）。
// - CoGetInstanceFromFile／CoGetInstanceFromIStorage：CLSID 取自參數，否則由 GetClassFile／ReadClassStg 判定；以 IPersistFile::Load（grfMode）或
//   IPersistStorage::Load 載入後依 MULTI_QI 逐一 QueryInterface；全部成功 S_OK、部分 CO_S_NOTALLINTERFACES、全部失敗 E_NOINTERFACE。
// - FreePropVariantArray：逐一 PropVariantClear，回傳第一個失敗。
// - BindMoniker：CreateBindCtx 後 IMoniker::BindToObject（grfOpt 必須為 0）。
// - OleNoteObjectVisible：CoLockObjectExternal(pUnknown, fVisible, FALSE)。
// - OleQueryCreateFromData：資料物件列出 Embedded Object／Embed Source 為 S_OK；只有 CF_METAFILEPICT／CF_BITMAP／CF_DIB／CF_ENHMETAFILE 為 OLE_S_STATIC；否則 S_FALSE。
//   OleQueryLinkFromData：列出 Link Source 或可作為連結的檔名時回 S_OK。格式以 DATADIR_GET 列舉。
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "service_callback_task.hpp"
#include "com_agile_layout.h"
#include "adsi_enumerator_layout.h"
#include "atl_runtime_settings.hpp"
#include "atl_module_layout.h"
#include "x64arm/windows_gui_abi.hpp"
#include <algorithm>
#include <array>

namespace x64arm {
namespace {
constexpr std::uint32_t e_invalidarg=0x80070057U,e_pointer=0x80004003U,e_outofmemory=0x8007000eU,e_nointerface=0x80004002U,co_s_notallinterfaces=0x00080012U;
constexpr std::array<std::uint8_t,16> iid_persist_file{0x0b,0x01,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
constexpr std::array<std::uint8_t,16> iid_persist_storage{0x0a,0x01,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
}
std::span<const WindowsServiceDescriptor> ole_wrapper_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
#define ATL_RUNTIME(tag,dll,value) {"internal-atl-config","AtlV" #tag,1},
#define ATL_REG_RUNTIME(tag,dll,value,slot) ATL_RUNTIME(tag,dll,value) \
    {"internal-atl-config","AtlW" #tag,1},{"internal-atl-config","AtlR" #tag,1},
#include "atl_runtime_versions.inc"
#undef ATL_REG_RUNTIME
#undef ATL_RUNTIME
#define ATL_RUNTIME(tag,dll,value) \
    {"internal-atl-persist-" dll,"AtlIPersistStreamInit_Load",4},{"internal-atl-persist-" dll,"AtlIPersistStreamInit_Save",5}, \
    {"internal-atl-persist-" dll,"AtlIPersistPropertyBag_Load",5},{"internal-atl-persist-" dll,"AtlIPersistPropertyBag_Save",6},
#define ATL_REG_RUNTIME(tag,dll,value,slot) ATL_RUNTIME(tag,dll,value)
#include "atl_runtime_versions.inc"
#undef ATL_REG_RUNTIME
#undef ATL_RUNTIME
        {"internal-atl-ax","AtlAxGetControl",2},{"internal-atl-ax","AtlAxGetHost",2},
        {"internal-atl-wait","AtlWaitWithMessageLoop",1},
        {"internal-atl-error","AtlSetErrorInfo",7},
#define ATL_SERVER(dll,api,ord,argc) {"internal-atl-server-" dll,#api,argc},
#include "atl_module_server_exports.inc"
#undef ATL_SERVER
        {"internal-atl-typelib","AtlUnRegisterModuleTypeLib",3},
        {"internal-atl-categories","AtlRegisterClassCategoriesHelper",3},{"internal-atl-categories","AtlLegacyRegisterClassCategoriesHelper",3},
        {"internal-atl-source","AtlGetObjectSourceInterface",5},{"internal-atl-source","AtlLegacyGetObjectSourceInterface",5},
        {"internal-atl-interface","AtlComPtrAssign",2},{"internal-atl-interface","AtlComQIPtrAssign",3},
        {"internal-atl-interface","AtlInternalQueryInterface",4},
#define ATL_CLASS_GET(name,kind) {"internal-atl-class",#name,4},
#define ATL_CLASS_REG(prefix) {"internal-atl-class",#prefix "RegisterClassObjects",3},{"internal-atl-class",#prefix "RevokeClassObjects",1},
#include "atl_class_objects.inc"
#undef ATL_CLASS_REG
#undef ATL_CLASS_GET
        {"internal-atl-typelib","AtlModuleLoadTypeLib",4},{"internal-atl-typelib","AtlLoadTypeLib",4},
        {"internal-atl-typelib","AtlModuleRegisterTypeLib",2},{"internal-atl-typelib","AtlRegisterTypeLib",2},
        {"internal-atl-typelib","AtlModuleUnRegisterTypeLib",2},{"internal-atl-typelib","AtlUnRegisterTypeLib",2},
        {"internal-atl-module","AtlModuleInit",3},{"internal-atl-module","AtlModuleTerm",1},
        {"internal-atl-module","AtlLegacyAddTermFunc",3},{"internal-atl-module","AtlModuleAddTermFunc",3},
        {"internal-atl-module","AtlCallTermFunc",1},
        {"internal-atl-window","AtlModuleAddCreateWndData",3},{"internal-atl-window","AtlModuleExtractCreateWndData",1},
        {"internal-atl-window","AtlWinModuleAddCreateWndData",3},{"internal-atl-window","AtlWinModuleExtractCreateWndData",1},
        {"internal-atl-window","AtlModuleRegisterWndClassInfoA",3},{"internal-atl-window","AtlModuleRegisterWndClassInfoW",3},
        {"internal-atl-window","AtlWinModuleRegisterWndClassInfoA",4},{"internal-atl-window","AtlWinModuleRegisterWndClassInfoW",4},
        {"internal-atl-window","AtlWinModuleRegisterClassExA",2},{"internal-atl-window","AtlWinModuleRegisterClassExW",2},
        {"internal-atl-window","AtlWinModuleInit",1},{"internal-atl-window","AtlWinModuleTerm",2},
        {"internal-atl-marshal","AtlFreeMarshalStream",1},
        {"internal-atl-marshal","AtlMarshalPtrInProc",3},{"internal-atl-marshal","AtlUnmarshalPtr",3},
        {"ole32.dll","WdtpInterfacePointer_UserSize",5},
        {"ole32.dll","WdtpInterfacePointer_UserMarshal",5},
        {"ole32.dll","WdtpInterfacePointer_UserUnmarshal",4},
        {"ole32.dll","WdtpInterfacePointer_UserFree",1},
        {"combase.dll","WdtpInterfacePointer_UserSize",5},
        {"combase.dll","WdtpInterfacePointer_UserMarshal",5},
        {"combase.dll","WdtpInterfacePointer_UserUnmarshal",4},
        {"combase.dll","WdtpInterfacePointer_UserFree",1},
        {"combase.dll","WdtpInterfacePointer_UserSize64",5},
        {"combase.dll","WdtpInterfacePointer_UserMarshal64",5},
        {"combase.dll","WdtpInterfacePointer_UserUnmarshal64",4},
        {"combase.dll","WdtpInterfacePointer_UserFree64",1},
        // OLE Automation／資料傳輸的 user marshal（windows_ole_variant_marshal.inc）：Size 的 StartingSize 是 ULONG。
        {"oleaut32.dll","VARIANT_UserSize",3,0,0,0x2},{"oleaut32.dll","VARIANT_UserMarshal",3},
        {"oleaut32.dll","VARIANT_UserUnmarshal",3},{"oleaut32.dll","VARIANT_UserFree",2},
        {"oleaut32.dll","LPSAFEARRAY_UserSize",3,0,0,0x2},{"oleaut32.dll","LPSAFEARRAY_UserMarshal",3},
        {"oleaut32.dll","LPSAFEARRAY_UserUnmarshal",3},{"oleaut32.dll","LPSAFEARRAY_UserFree",2},
        {"ole32.dll","STGMEDIUM_UserSize",3,0,0,0x2},{"ole32.dll","STGMEDIUM_UserMarshal",3},
        {"ole32.dll","STGMEDIUM_UserUnmarshal",3},{"ole32.dll","STGMEDIUM_UserFree",2},
        {"ole32.dll","CoCreateInstanceFromApp",6,0,0,0x14},{"ole32.dll","CoGetInstanceFromFile",8,0,0,0x58},{"ole32.dll","CoGetInstanceFromIStorage",7,0,0,0x28},
        {"ole32.dll","ReadOleStg",6},{"ole32.dll","WriteOleStg",4,0,0,4},
        {"ole32.dll","OpenOrCreateStream",3},{"ole32.dll","ReadStringStream",2},{"ole32.dll","WriteStringStream",2},
        {"ole32.dll","FreePropVariantArray",2,0,0,0x1},{"ole32.dll","BindMoniker",4,0,0,0x2},{"ole32.dll","OleNoteObjectVisible",2,0,0,0x2},
        {"ole32.dll","OleQueryCreateFromData",1},{"ole32.dll","OleQueryLinkFromData",1},
        {"activeds.dll","ADsGetObject",3},{"activeds.dll","ADsOpenObject",6,0,0,8},
        {"activeds.dll","ADsBuildEnumerator",2},{"activeds.dll","ADsEnumerateNext",4,0,0,2},{"activeds.dll","ADsFreeEnumerator",1}};
    return table;
}
std::optional<std::uint32_t> WindowsServices::invoke_ole_wrappers(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(service.family=="internal-atl-config"){
        const WindowsCall call(state,memory,service);
        for(const auto& version:atl::versions){
            if(service.symbol==version.query_version){
                call.return_to(state,version.version);
                return std::nullopt;
            }
            if(service.symbol!=version.get_registration && service.symbol!=version.set_registration)continue;
            const auto cell=atl_registration_address(version.dll);
            const auto value=call(0);
            if(service.symbol==version.set_registration){
                memory.store(cell,8,static_cast<std::uint8_t>(value)!=0);
            }else if(value){
                memory.store(GuestAddress{value},8,memory.load(cell,8));
            }else{
                call.return_to(state,e_pointer);
                return std::nullopt;
            }
            call.return_to(state,0);
            return std::nullopt;
        }
        throw std::logic_error("未知的 ATL 版本服務");
    }
    return nested_continuation(state,memory,"ole32 包裝函式",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
        const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);const auto name=service.symbol;
        std::vector<std::uint64_t> blocks;
        struct Release {WindowsServices& self;GuestMemory& m;GuestState& s;std::vector<std::uint64_t>& blocks;~Release(){for(const auto block:blocks)(void)self.free_heap(m,block,s);}} release{*this,m,s,blocks};
        const auto scratch=[&](std::size_t size)->std::uint64_t{const auto block=allocate_heap(m,std::max<std::size_t>(size,1));if(!block)throw std::bad_alloc{};m.fill(GuestAddress{block},0,std::max<std::size_t>(size,1));blocks.push_back(block);return block;};
        const auto bytes=[&](std::span<const std::uint8_t> value){const auto block=scratch(value.size());m.write(GuestAddress{block},value);return block;};
        const auto api=[&](std::string_view dll,std::string_view symbol,std::vector<std::uint64_t> arguments)->service_callback::Task<std::uint64_t>{
            co_return co_await service_callback::call_value(resolve(dll,symbol).value,std::move(arguments));
        };
        const auto method=[&](std::uint64_t object,unsigned index){return m.load(GuestAddress{m.load(GuestAddress{object},bits)+std::uint64_t{index}*unit},bits);};
        const auto com=[&](std::uint64_t object,unsigned index,std::vector<std::uint64_t> arguments)->service_callback::Task<std::uint64_t>{
            arguments.insert(arguments.begin(),object);co_return co_await service_callback::call_value(method(object,index),std::move(arguments));
        };
        if (service.family=="internal-atl-ax") {
            const auto output=call(1);
            if (!output) co_return finish(e_pointer);
            const auto message=gui_registered_message(name=="AtlAxGetHost"?u"WM_ATLGETHOST":u"WM_ATLGETCONTROL");
            const auto object=message?co_await api("user32.dll","SendMessageW",{call(0),message,0,0}):0;
            m.store(GuestAddress{output},bits,object);
            co_return finish(object?0:0x80004005U);
        }
        constexpr std::string_view atl_server_prefix="internal-atl-server-";
        if (service.family.starts_with(atl_server_prefix)) {
#include "windows_atl_module_server.inc"
        }
        constexpr std::string_view atl_persist_prefix="internal-atl-persist-";
        if (service.family.starts_with(atl_persist_prefix)) {
#include "windows_atl_persistence.inc"
        }
        if (service.family == "internal-atl-categories") {
#include "windows_atl_class_categories.inc"
        }
        if (service.family == "internal-atl-source") {
#include "windows_atl_object_source.inc"
        }
        if (service.family == "internal-atl-error") {
            const auto clsid = call(0), help_file = call(3), iid = call(4), instance = call(6);
            const auto help_id = static_cast<std::uint32_t>(call(2));
            auto description = call(1);
            auto status = static_cast<std::uint32_t>(call(5));
            const bool use_resource = description <= UINT16_MAX;
            if (!status) status = use_resource ? (0x80040000U | static_cast<std::uint32_t>(description))
                                               : 0x80020009U; // DISP_E_EXCEPTION
            constexpr WindowsGuid error_iid{0x20,0xb1,0xf2,0x1c,0x7d,0x54,0x1b,0x10,0x8e,0x65,8,0,0x2b,0x2b,0xd1,0x19};
            std::uint64_t builder_at;
            try {
                builder_at = scratch(3 * unit + error_iid.size() + (use_resource ? 1024 * sizeof(char16_t) : 0));
            } catch (const std::bad_alloc&) {
                co_return finish(status);
            }
            const auto source_at = builder_at + unit, info_at = source_at + unit, error_type = info_at + unit;
            m.write(GuestAddress{error_type},error_iid);
            if (use_resource) {
                const auto resource_id = description;
                description = error_type + error_iid.size();
                if (!(co_await api("user32.dll","LoadStringW",{instance,resource_id,description,1024})))
                    m.write(GuestAddress{description},utf16_bytes(u"Unknown Error"));
            }
            // 三個輸出槽分開，讓既有 COM 服務處理字串、引用及每個執行緒的錯誤物件。
            if (co_await api("oleaut32.dll","CreateErrorInfo",{builder_at})) co_return finish(status);
            const auto builder = m.load(GuestAddress{builder_at},bits);
            (void)co_await com(builder,3,{iid});
            (void)co_await api("ole32.dll","ProgIDFromCLSID",{clsid,source_at});
            const auto source = m.load(GuestAddress{source_at},bits);
            if (source) {
                (void)co_await com(builder,4,{source});
                (void)co_await api("ole32.dll","CoTaskMemFree",{source});
            }
            if (help_id && help_file) {
                (void)co_await com(builder,7,{help_id});
                (void)co_await com(builder,6,{help_file});
            }
            (void)co_await com(builder,5,{description});
            if (!(co_await com(builder,0,{error_type,info_at}))) {
                const auto info = m.load(GuestAddress{info_at},bits);
                (void)co_await api("oleaut32.dll","SetErrorInfo",{0,info});
                (void)co_await com(info,2,{});
            }
            (void)co_await com(builder,2,{});
            co_return finish(status);
        }
        if (service.family == "internal-atl-typelib") {
#include "windows_atl_type_library.inc"
        }
        if (service.family == "internal-atl-class") {
#include "windows_atl_class_objects.inc"
        }
        if (service.family == "internal-atl-module") {
#include "windows_atl_module.inc"
        }
        if (service.family == "internal-atl-window") {
            const auto module = call(0);
            const bool legacy = name.starts_with("AtlModule");
            const auto lock = module + atl_window_lock_offset(unit, legacy);
            if (name.find("Register") != std::string_view::npos) {
#include "windows_atl_window_class.inc"
            }
            const auto head = module + atl_window_head_offset(unit, legacy);
            if (name == "AtlWinModuleInit" || name == "AtlWinModuleTerm") {
                if (!module) co_return finish(e_invalidarg);
                const auto size = m.load(GuestAddress{module}, 32);
                if (name == "AtlWinModuleTerm" && !size) co_return finish(0);
                if (size != atl_window_module_size(unit)) co_return finish(e_invalidarg);
                if (name == "AtlWinModuleInit") {
                    if (!(co_await api("kernel32.dll", "InitializeCriticalSectionEx", {lock, 0, 0}))) {
                        const auto error = static_cast<std::uint32_t>(co_await api("kernel32.dll", "GetLastError", {}));
                        co_return finish(static_cast<std::int32_t>(error) > 0 ? 0x80070000U | (error & 0xffffU) : error);
                    }
                    m.store(GuestAddress{head}, bits, 0);
                } else {
                    const auto atoms = m.load(GuestAddress{head + unit}, bits);
                    const auto count = static_cast<std::int32_t>(m.load(GuestAddress{head + 2 * unit}, 32));
                    const auto instance = call(1);
                    auto address = atoms;
                    for (std::int32_t i = 0; i < count; ++i, address += 2) {
                        const auto atom = m.load(GuestAddress{address}, 16);
                        (void)co_await api("user32.dll", "UnregisterClassW", {atom, instance});
                    }
                    if (atoms) (void)co_await api("msvcrt.dll", "free", {atoms});
                    m.fill(GuestAddress{head + unit}, 0, unit + 8);
                    (void)co_await api("kernel32.dll", "DeleteCriticalSection", {lock});
                    m.store(GuestAddress{module}, 32, 0);
                }
                co_return finish(0);
            }
            const bool add = name.ends_with("AddCreateWndData");
            const auto node = add ? call(1) : 0;
            if (!module || (add && !node)) co_return finish(0);
            auto object = add ? call(2) : 0;
            const auto thread = thread_identifier(threads_.current);
            (void)co_await api("kernel32.dll", "EnterCriticalSection", {lock});
            if (add) {
                m.store(GuestAddress{node}, bits, object);
                m.store(GuestAddress{node + unit}, 32, thread);
                m.store(GuestAddress{node + 2 * unit}, bits, m.load(GuestAddress{head}, bits));
                m.store(GuestAddress{head}, bits, node);
            } else {
                auto link = head;
                while (const auto current = m.load(GuestAddress{link}, bits)) {
                    if (m.load(GuestAddress{current + unit}, 32) == thread) {
                        object = m.load(GuestAddress{current}, bits);
                        m.store(GuestAddress{link}, bits, m.load(GuestAddress{current + 2 * unit}, bits));
                        break;
                    }
                    link = current + 2 * unit;
                }
            }
            (void)co_await api("kernel32.dll", "LeaveCriticalSection", {lock});
            co_return finish(object);
        }
        if(service.family=="internal-atl-wait"){
            // 由 User32 的共同等待入口掛起客體執行緒；允許已看過的佇列輸入喚醒等待。
            GuestScratch temporary(*this,m,s);
            const auto buffer=temporary.allocate(unit+(x86_?32U:48U));
            if(!buffer){last_error_=8;co_return finish(0);}
            const auto handle=call(0),message=buffer+unit;
            m.store(GuestAddress{buffer},bits,handle);
            constexpr unsigned all_input=0x1cff, input_available=4;
            for(;;){
                const auto wait=static_cast<std::uint32_t>(co_await api("user32.dll","MsgWaitForMultipleObjectsEx",
                    {1,buffer,UINT32_MAX,all_input,input_available}));
                if(wait!=1)co_return finish(wait==0);
                while(co_await api("user32.dll","PeekMessageW",{message,0,0,0,0})){
                    const auto window=m.load(GuestAddress{message},bits);
                    const bool wide=(co_await api("user32.dll","IsWindowUnicode",{window}))!=0;
                    const auto got=static_cast<std::int32_t>(co_await api("user32.dll",wide?"GetMessageW":"GetMessageA",{message,0,0,0}));
                    if(got>0){
                        (void)co_await api("user32.dll","TranslateMessage",{message});
                        (void)co_await api("user32.dll",wide?"DispatchMessageW":"DispatchMessageA",{message});
                    }
                    if(!(co_await api("kernel32.dll","WaitForSingleObject",{handle,0})))co_return finish(1);
                }
            }
        }
        if(service.family=="internal-atl-interface"){
            if(name!="AtlInternalQueryInterface"){
                const auto slot=call(0),value=call(1);
                if(!slot)co_return finish(0);
                if(name=="AtlComPtrAssign"){
                    if(value)(void)co_await com(value,1,{});
                    const auto old=m.load(GuestAddress{slot},bits);
                    if(old)(void)co_await com(old,2,{});
                    m.store(GuestAddress{slot},bits,value);
                    co_return finish(value);
                }
                const auto old=m.load(GuestAddress{slot},bits);
                if(!value || (co_await com(value,0,{call(2),slot})&0x80000000U))
                    m.store(GuestAddress{slot},bits,0);
                if(old)(void)co_await com(old,2,{});
                co_return finish(m.load(GuestAddress{slot},bits));
            }
            const auto object=call(0),iid=call(2),out=call(3);
            auto entry=call(1);
            if(!object || !entry || !iid)co_return finish(e_invalidarg);
            if(!out)co_return finish(e_pointer);
            const auto pointer=[&](std::uint64_t value){return x86_?value&UINT32_MAX:value;};
            const auto read_guid=[&](std::uint64_t address){
                std::array<std::uint8_t,16> data;m.read(GuestAddress{address},data);return data;
            };
            if(!std::ranges::equal(read_guid(iid),com_agile_iunknown)){
                for(;;entry=pointer(entry+3*unit)){
                    const auto callback=m.load(GuestAddress{pointer(entry+2*unit)},bits);
                    if(!callback){m.store(GuestAddress{out},bits,0);co_return finish(e_nointerface);}
                    const auto match=m.load(GuestAddress{entry},bits);
                    if(match && read_guid(match)!=read_guid(iid))continue;
                    if(callback==1)break;
                    const auto data=m.load(GuestAddress{pointer(entry+unit)},bits);
                    const auto hr=static_cast<std::uint32_t>(co_await service_callback::call_value(callback,{object,iid,out,data}));
                    if(!hr)co_return finish(0);
                    if(match && (hr&0x80000000U)){m.store(GuestAddress{out},bits,0);co_return finish(hr);}
                }
            }
            const auto result=pointer(object+m.load(GuestAddress{pointer(entry+unit)},bits));
            (void)co_await com(result,1,{});
            m.store(GuestAddress{out},bits,result);
            co_return finish(0);
        }
        try{
            if (service.family=="activeds.dll" && (name=="ADsGetObject" || name=="ADsOpenObject")) {
#include "windows_adsi_bind.inc"
            }
            if (service.family == "activeds.dll") {
                constexpr std::uint32_t bad_parameter = 0x80005008U;
                const auto object = call(0);
                if (name == "ADsFreeEnumerator") {
                    if (!object) co_return finish(bad_parameter);
                    (void)co_await com(object,2,{});
                    co_return finish(0);
                }
                if (name == "ADsEnumerateNext") {
                    const auto count = static_cast<std::uint32_t>(call(1));
                    if (!object || (!call(2) && count) || (!call(3) && count != 1))
                        co_return finish(bad_parameter);
                    co_return finish(static_cast<std::uint32_t>(co_await com(object,3,{count,call(2),call(3)})));
                }
                const auto output = call(1);
                if (!output) co_return finish(bad_parameter);
                m.store(GuestAddress{output},bits,0);
                if (!object) co_return finish(bad_parameter);
                const auto temporary = scratch(unit);
                const auto iid = bytes(adsi_enum_iid);
                const auto status = static_cast<std::uint32_t>(co_await com(object,8,{temporary}));
                if (status & 0x80000000U) co_return finish(status);
                const auto unknown = m.load(GuestAddress{temporary},bits);
                if (!unknown) co_return finish(e_nointerface);
                const auto result = static_cast<std::uint32_t>(co_await com(unknown,0,{iid,output}));
                (void)co_await com(unknown,2,{});
                co_return finish(result);
            }
            if(service.family=="internal-atl-marshal"){
                const bool create=name=="AtlMarshalPtrInProc", free_stream=name=="AtlFreeMarshalStream";
                const auto input=call(0),iid=free_stream?0:call(1),output=free_stream?0:call(2);
                if(!free_stream){
                    if(!output)co_return finish(e_pointer);
                    m.store(GuestAddress{output},bits,0);
                }
                if(create){
                    auto hr=static_cast<std::uint32_t>(co_await api("ole32.dll","CreateStreamOnHGlobal",{0,1,output}));
                    if(hr&0x80000000U)co_return finish(hr);
                    const auto stream=m.load(GuestAddress{output},bits);
                    // MSHCTX_INPROC、MSHLFLAGS_TABLESTRONG：最後一次釋放封送資料前可重複解封送。
                    hr=static_cast<std::uint32_t>(co_await api("ole32.dll","CoMarshalInterface",{stream,iid,input,3,0,1}));
                    if(hr&0x80000000U){
                        (void)co_await com(stream,2,{});
                        m.store(GuestAddress{output},bits,0);
                    }
                    co_return finish(hr);
                }
                const auto stream=input;
                if(!stream)co_return finish(free_stream?0:e_invalidarg);
                // IStream::Seek 的 LARGE_INTEGER 在 Win32 佔兩個堆疊槽。ATL 回傳後續 COM 呼叫的 HRESULT。
                std::vector<std::uint64_t> seek_args(x86_?4:3,0);
                (void)co_await com(stream,5,std::move(seek_args));
                if(!free_stream)co_return finish(static_cast<std::uint32_t>(co_await api("ole32.dll","CoUnmarshalInterface",{stream,iid,output})));
                const auto hr=static_cast<std::uint32_t>(co_await api("ole32.dll","CoReleaseMarshalData",{stream}));
                (void)co_await com(stream,2,{});
                co_return finish(hr);
            }
            if(name=="CoCreateInstanceFromApp")
                co_return finish(static_cast<std::uint32_t>(co_await api("ole32.dll","CoCreateInstanceEx",{call(0),call(1),call(2),0,call(4),call(5)})));
#include "windows_propvariant_aggregate.inc"
#include "windows_ole_record.inc"
#include "windows_ole_interface_marshal.inc"
#include "windows_ole_variant_marshal.inc"
            if(name=="OpenOrCreateStream"){
                const auto storage=call(0),stream_name=call(1),out=call(2);
                if(!out)co_return finish(e_pointer);
                m.store(GuestAddress{out},bits,0);
                if(!storage || !stream_name)co_return finish(e_invalidarg);
                // STGM_READWRITE | STGM_SHARE_EXCLUSIVE；建立時保留已存在的內容。
                constexpr unsigned mode=0x12;
                auto hr=static_cast<std::uint32_t>(co_await com(storage,3,{stream_name,mode,0,0,out}));
                if(hr==0x80030050U)
                    hr=static_cast<std::uint32_t>(co_await com(storage,4,{stream_name,0,mode,0,out}));
                co_return finish(hr);
            }
            if(name=="WriteStringStream" || name=="ReadStringStream"){
                const bool writing=name=="WriteStringStream";
                const auto stream=call(0),text=call(1);
                if(!writing){
                    if(!text)co_return finish(e_pointer);
                    m.store(GuestAddress{text},bits,0);
                }
                if(!stream)co_return finish(e_invalidarg);
                const auto header=scratch(8);
                if(writing){
                    std::uint32_t size=0;
                    if(text){
                        do{
                            if(size>UINT32_MAX-2 || text>UINT64_MAX-size)co_return finish(e_invalidarg);
                            size+=2;
                        }while(m.load(GuestAddress{text+(size-2)},16));
                    }
                    m.store(GuestAddress{header},32,size);
                    auto hr=static_cast<std::uint32_t>(co_await com(stream,4,{header,4,0}));
                    if(!hr && size)hr=static_cast<std::uint32_t>(co_await com(stream,4,{text,size,0}));
                    co_return finish(hr);
                }
                const auto read=[&](std::uint64_t dest,std::uint32_t count)->service_callback::Task<std::uint32_t>{
                    m.store(GuestAddress{header+4},32,0);
                    const auto hr=static_cast<std::uint32_t>(co_await com(stream,3,{dest,count,header+4}));
                    co_return hr?hr:static_cast<std::uint32_t>(m.load(GuestAddress{header+4},32)!=count);
                };
                if(const auto hr=co_await read(header,4))co_return finish(hr);
                const auto size=static_cast<std::uint32_t>(m.load(GuestAddress{header},32));
                if(!size)co_return finish(0);
                if(size>INT32_MAX)co_return finish(0x80004005U);
                const auto data=co_await api("ole32.dll","CoTaskMemAlloc",{size});
                if(!data)co_return finish(e_outofmemory);
                std::uint32_t hr=0;
                std::exception_ptr failure;
                try{
                    hr=co_await read(data,size);
                    if(!hr)m.store(GuestAddress{text},bits,data);
                }catch(...){failure=std::current_exception();}
                if(hr || failure)(void)co_await api("ole32.dll","CoTaskMemFree",{data});
                if(failure)std::rethrow_exception(failure);
                co_return finish(hr);
            }
            if(name=="FreePropVariantArray"){
                const auto count=static_cast<std::uint32_t>(call(0));const auto items=call(1);if(count && !items)co_return finish(e_invalidarg);
                const unsigned stride=x86_?16U:24U;std::uint32_t first=0;
                for(std::uint32_t i=0;i<count;++i){const auto result=static_cast<std::uint32_t>(co_await api("ole32.dll","PropVariantClear",{items+std::uint64_t{i}*stride}));if(result && !first)first=result;}
                co_return finish(first);
            }
            if(name=="BindMoniker"){
                // (pmk, grfOpt, riidResult, ppvResult)
                if(!call(3))co_return finish(e_pointer);m.store(GuestAddress{call(3)},bits,0);
                if(!call(0) || static_cast<std::uint32_t>(call(1)) || !call(2))co_return finish(e_invalidarg);
                const auto context_at=scratch(unit);
                if(const auto status=static_cast<std::uint32_t>(co_await api("ole32.dll","CreateBindCtx",{0,context_at})))co_return finish(status);
                const auto context=m.load(GuestAddress{context_at},bits);
                const auto result=static_cast<std::uint32_t>(co_await com(call(0),8,{context,0,call(2),call(3)})); // IMoniker::BindToObject
                (void)co_await com(context,2,{});
                co_return finish(result);
            }
            if(name=="OleNoteObjectVisible"){
                if(!call(0))co_return finish(e_invalidarg);
                co_return finish(static_cast<std::uint32_t>(co_await api("ole32.dll","CoLockObjectExternal",{call(0),static_cast<std::uint32_t>(call(1))?1U:0U,0})));
            }
            if(name=="OleQueryCreateFromData" || name=="OleQueryLinkFromData"){
                if(!call(0))co_return finish(e_invalidarg);
                const auto enum_at=scratch(unit);
                if(static_cast<std::uint32_t>(co_await com(call(0),8,{1,enum_at})))co_return finish(1); // IDataObject::EnumFormatEtc(DATADIR_GET)；無法列舉時視為沒有可用格式
                const auto enumerator=m.load(GuestAddress{enum_at},bits);if(!enumerator)co_return finish(1);
                const auto registered=[&](std::u16string_view format)->service_callback::Task<std::uint32_t>{
                    co_return static_cast<std::uint32_t>(co_await api("user32.dll","RegisterClipboardFormatW",{bytes(utf16_bytes(format))}))&0xffffU;};
                const auto embedded=co_await registered(u"Embedded Object"),source=co_await registered(u"Embed Source"),link=co_await registered(u"Link Source");
                const auto filename=co_await registered(u"FileName"),filename_w=co_await registered(u"FileNameW");
                const unsigned stride=x86_?20U:32U;const auto items=scratch(16*stride),fetched=scratch(4);
                bool embed=false,linkable=false,picture=false;
                for(unsigned round=0;round<4096;++round){
                    m.store(GuestAddress{fetched},32,0);const auto status=static_cast<std::uint32_t>(co_await com(enumerator,3,{16,items,fetched})); // IEnumFORMATETC::Next
                    const auto count=std::min<std::uint32_t>(static_cast<std::uint32_t>(m.load(GuestAddress{fetched},32)),16);
                    for(std::uint32_t i=0;i<count;++i){
                        const auto at=items+std::uint64_t{i}*stride;const auto format=static_cast<std::uint32_t>(m.load(GuestAddress{at},16));
                        const bool file=format && (format==filename || format==filename_w);
                        if(file || (format && (format==embedded || format==source)))embed=true;
                        if(file || (format && format==link))linkable=true;
                        if(format==3 || format==2 || format==8 || format==14)picture=true;
                        if(const auto device=m.load(GuestAddress{at+unit},bits))(void)co_await api("ole32.dll","CoTaskMemFree",{device});
                    }
                    if(status || count<16)break;
                }
                (void)co_await com(enumerator,2,{});
                if(name=="OleQueryLinkFromData")co_return finish(linkable?0U:1U);
                co_return finish(embed?0U:picture?0x00040001U:1U); // OLE_S_STATIC
            }
            if(name=="CoGetInstanceFromFile" || name=="CoGetInstanceFromIStorage"){
                // 檔案：(pServerInfo, pClsid, punkOuter, dwClsCtx, grfMode, pwszName, dwCount, pResults)；儲存體：(pServerInfo, pClsid, punkOuter, dwClsCtx, pstg, dwCount, pResults)
                const bool file=name=="CoGetInstanceFromFile";
                const auto source=call(file?5:4);const auto count=static_cast<std::uint32_t>(call(file?6:5));const auto results=call(file?7:6);
                if(!source || !count || !results || count>4096)co_return finish(e_invalidarg);
                const unsigned stride=x86_?12U:24U;
                for(std::uint32_t i=0;i<count;++i){const auto at=results+std::uint64_t{i}*stride;m.store(GuestAddress{at+unit},bits,0);m.store(GuestAddress{at+2*unit},32,e_nointerface);}
                auto clsid=call(1);
                if(!clsid){clsid=scratch(16);
                    const auto status=static_cast<std::uint32_t>(co_await api("ole32.dll",file?"GetClassFile":"ReadClassStg",{source,clsid}));if(status)co_return finish(status);}
                const auto object_at=scratch(unit);
                const auto interface_id=bytes(file?iid_persist_file:iid_persist_storage);
                if(const auto status=static_cast<std::uint32_t>(co_await api("ole32.dll","CoCreateInstance",{clsid,call(2),call(3),interface_id,object_at})))co_return finish(status);
                const auto object=m.load(GuestAddress{object_at},bits);
                // IPersistFile::Load 為第 5 個方法（IUnknown 3、GetClassID、IsDirty 之後）；IPersistStorage::Load 為第 7 個（InitNew 之後）。
                const auto loaded=static_cast<std::uint32_t>(file?co_await com(object,5,{source,static_cast<std::uint32_t>(call(4))}):co_await com(object,6,{source}));
                if(loaded&0x80000000U){(void)co_await com(object,2,{});co_return finish(loaded);}
                std::uint32_t succeeded=0;
                for(std::uint32_t i=0;i<count;++i){
                    const auto at=results+std::uint64_t{i}*stride;const auto iid=m.load(GuestAddress{at},bits);
                    const auto status=iid?static_cast<std::uint32_t>(co_await com(object,0,{iid,at+unit})):e_pointer;m.store(GuestAddress{at+2*unit},32,status);if(!status)++succeeded;
                }
                (void)co_await com(object,2,{});
                co_return finish(succeeded==count?0U:succeeded?co_s_notallinterfaces:e_nointerface);
            }
        }catch(const MemoryFault&){co_return finish(e_invalidarg);}catch(const std::bad_alloc&){co_return finish(e_outofmemory);}
        throw HostCallFault("未知的 ole32 包裝函式");
    });
}
}
