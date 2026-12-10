#include "ansi_codepage.hpp"
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "service_callback_task.hpp"
#include "windows_sddl.hpp"
#include <algorithm>
#include <vector>
#include <string>
#include <span>
#include <mutex>
#include <map>
#include <cstdlib>
#include <cstdio>
#include <array>

namespace x64arm {
namespace {
constexpr std::uint32_t rpc_ok=0,rpc_invalid_parameter=87,rpc_no_memory=14,rpc_invalid_string_binding=1700,rpc_wrong_kind=1715,rpc_invalid_binding=1702;
constexpr std::uint32_t rpc_protseq_not_supported=1703,rpc_invalid_string_uuid=1705,rpc_server_unavailable=1722,rpc_no_call_active=1725;
constexpr std::uint32_t rpc_unknown_authn_service=1747,rpc_unknown_authn_level=1748,ept_not_registered=1753,rpc_null_context=1775;
// winerror 的 RPC_S_WRONG_KIND_OF_BINDING（1701）、RPC_S_INVALID_RPC_PROTSEQ（1704）、RPC_S_INVALID_TIMEOUT（1709）、
// RPC_S_NOT_LISTENING（1715）、RPC_S_BINDING_HAS_NO_AUTH（1746）。
constexpr std::uint32_t rpc_wrong_kind_of_binding=1701,rpc_invalid_protseq=1704,rpc_invalid_timeout=1709,rpc_not_listening=1715,rpc_no_auth=1746;
enum class RpcTransport : std::uint32_t {connection=1,datagram=2,local=4};
struct RpcProtocol {std::u16string_view name; RpcTransport transport;};
constexpr RpcProtocol rpc_protocols[]{
    {u"ncalrpc",RpcTransport::local}, {u"ncacn_np",RpcTransport::connection},
    {u"ncacn_ip_tcp",RpcTransport::connection}, {u"ncacn_http",RpcTransport::connection},
    {u"ncadg_ip_udp",RpcTransport::datagram}, {u"ncacn_hvsocket",RpcTransport::connection}
};
std::u16string fold(std::u16string_view text){std::u16string lower(text);for(auto& c:lower)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c+32);return lower;}
const RpcProtocol* find_protocol(std::u16string_view name){
    const auto lower=fold(name);
    for(const auto& protocol:rpc_protocols)if(protocol.name==lower)return &protocol;
    return nullptr;
}
bool uuid_text(std::u16string_view text){
    if(text.size()!=36)return false;
    for(std::size_t i=0;i<36;++i){const auto c=text[i];if(i==8 || i==13 || i==18 || i==23){if(c!=u'-')return false;continue;}
        if(!((c>=u'0' && c<=u'9') || (c>=u'a' && c<=u'f') || (c>=u'A' && c<=u'F')))return false;}
    return true;
}
// 字串 binding：[物件 UUID@]協定序列:[網路位址][[端點][,選項]]。
bool parse_binding(std::u16string_view text,RpcBinding& out,std::uint32_t& error){
    error=rpc_invalid_string_binding;
    std::size_t at=0;
    if(const auto mark=text.find(u'@');mark!=text.npos && mark<text.find(u':')){out.object=std::u16string(text.substr(0,mark));at=mark+1;
        if(!uuid_text(out.object)){error=rpc_invalid_string_uuid;return false;}}
    const auto colon=text.find(u':',at);if(colon==text.npos || colon==at)return false;
    out.protocol=std::u16string(text.substr(at,colon-at));at=colon+1;
    const auto open=text.find(u'[',at);
    out.address=std::u16string(text.substr(at,open==text.npos?text.npos:open-at));
    if(open!=text.npos){
        const auto close=text.find(u']',open);if(close==text.npos || close+1!=text.size())return false;
        const auto inside=text.substr(open+1,close-open-1);const auto comma=inside.find(u',');
        out.endpoint=std::u16string(inside.substr(0,comma));if(comma!=inside.npos)out.options=std::u16string(inside.substr(comma+1));
    }
    if(!find_protocol(out.protocol)){error=rpc_protseq_not_supported;return false;}
    error=rpc_ok;return true;
}
}
std::span<const WindowsServiceDescriptor> rpc_client_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        {"rpcrt4.dll","RpcStringBindingComposeW",6},{"rpcrt4.dll","RpcStringBindingComposeA",6},
        {"rpcrt4.dll","RpcStringBindingParseW",6},{"rpcrt4.dll","RpcStringBindingParseA",6},
        {"rpcrt4.dll","RpcBindingFromStringBindingW",2},{"rpcrt4.dll","RpcBindingFromStringBindingA",2},
        {"rpcrt4.dll","RpcBindingSetAuthInfoExW",7},{"rpcrt4.dll","RpcBindingSetAuthInfoExA",7},
        {"rpcrt4.dll","RpcBindingSetAuthInfoW",6},{"rpcrt4.dll","RpcBindingSetAuthInfoA",6},
        {"rpcrt4.dll","RpcBindingFree",1},{"rpcrt4.dll","I_RpcExceptionFilter",1},
        {"rpcrt4.dll","RpcServerInqCallAttributesW",2},{"rpcrt4.dll","RpcServerInqCallAttributesA",2},
        {"rpcrt4.dll","NdrClientCall3",3,0,0,0,true},{"rpcrt4.dll","NdrClientCall2",2,0,0,0,true},
        {"rpcrt4.dll","UuidCreateNil",1},{"rpcrt4.dll","UuidHash",2},{"rpcrt4.dll","DceErrorInqTextA",2},{"rpcrt4.dll","DceErrorInqTextW",2},
        {"rpcrt4.dll","I_RpcAllocate",1},{"rpcrt4.dll","I_RpcFree",1},{"rpcrt4.dll","I_RpcMapWin32Status",1},
        {"rpcrt4.dll","RpcBindingCopy",2},{"rpcrt4.dll","RpcBindingToStringBindingA",2},{"rpcrt4.dll","RpcBindingToStringBindingW",2},
        {"rpcrt4.dll","RpcBindingInqObject",2},{"rpcrt4.dll","RpcBindingSetObject",2},{"rpcrt4.dll","RpcBindingReset",1},{"rpcrt4.dll","RpcBindingVectorFree",1},
        {"rpcrt4.dll","RpcNetworkIsProtseqValidA",1},{"rpcrt4.dll","RpcNetworkIsProtseqValidW",1},{"rpcrt4.dll","RpcNetworkInqProtseqsA",1},{"rpcrt4.dll","RpcNetworkInqProtseqsW",1},
        {"rpcrt4.dll","RpcProtseqVectorFreeA",1},{"rpcrt4.dll","RpcProtseqVectorFreeW",1},{"rpcrt4.dll","RpcIfInqId",2},{"rpcrt4.dll","RpcRaiseException",1},
        {"rpcrt4.dll","RpcMgmtSetComTimeout",2},{"rpcrt4.dll","RpcMgmtInqComTimeout",2},{"rpcrt4.dll","I_RpcBindingInqTransportType",2},
        {"rpcrt4.dll","RpcBindingSetOption",3},{"rpcrt4.dll","RpcBindingInqOption",3},
        {"rpcrt4.dll","RpcIfIdVectorFree",1},{"rpcrt4.dll","RpcMgmtStatsVectorFree",1},
        {"rpcrt4.dll","RpcBindingInqAuthInfoA",6},{"rpcrt4.dll","RpcBindingInqAuthInfoW",6},{"rpcrt4.dll","RpcBindingInqAuthInfoExA",8},{"rpcrt4.dll","RpcBindingInqAuthInfoExW",8},
        {"rpcrt4.dll","RpcImpersonateClient",1},{"rpcrt4.dll","RpcRevertToSelf",0},{"rpcrt4.dll","RpcRevertToSelfEx",1},
        {"rpcrt4.dll","RpcBindingInqAuthClientA",6},{"rpcrt4.dll","RpcBindingInqAuthClientW",6},{"rpcrt4.dll","RpcBindingInqAuthClientExA",7},{"rpcrt4.dll","RpcBindingInqAuthClientExW",7},
        {"rpcrt4.dll","RpcBindingServerFromClient",2},{"rpcrt4.dll","RpcMgmtIsServerListening",1},{"rpcrt4.dll","RpcMgmtWaitServerListen",0},
        // 非同步呼叫狀態、伺服器介面登錄、端點對應器、管理查詢、訊息層與通訊協定塔（引數個數依公開標頭 rpcasync.h／rpcdce.h／rpcdcep.h）。
        {"rpcrt4.dll","RpcAsyncInitializeHandle",2},{"rpcrt4.dll","RpcAsyncGetCallStatus",1},{"rpcrt4.dll","RpcAsyncCompleteCall",2},
        {"rpcrt4.dll","RpcAsyncAbortCall",2},{"rpcrt4.dll","RpcAsyncCancelCall",2},{"rpcrt4.dll","I_RpcAsyncAbortCall",2},
        {"rpcrt4.dll","RpcServerRegisterIf",3},{"rpcrt4.dll","RpcServerRegisterIfEx",6},{"rpcrt4.dll","RpcServerRegisterIf2",7},{"rpcrt4.dll","RpcServerRegisterIf3",8},
        {"rpcrt4.dll","RpcServerUnregisterIf",3},{"rpcrt4.dll","RpcServerUnregisterIfEx",3},
        {"rpcrt4.dll","RpcServerUseProtseqA",3},{"rpcrt4.dll","RpcServerUseProtseqW",3},{"rpcrt4.dll","RpcServerUseProtseqEpA",4},{"rpcrt4.dll","RpcServerUseProtseqEpW",4},
        {"rpcrt4.dll","RpcServerUseProtseqEpExA",5},{"rpcrt4.dll","RpcServerUseProtseqEpExW",5},{"rpcrt4.dll","RpcServerListen",3},{"rpcrt4.dll","RpcMgmtStopServerListening",1},
        {"rpcrt4.dll","RpcServerInqBindings",1},{"rpcrt4.dll","RpcServerRegisterAuthInfoA",4},{"rpcrt4.dll","RpcServerRegisterAuthInfoW",4},
        {"rpcrt4.dll","RpcEpRegisterA",4},{"rpcrt4.dll","RpcEpRegisterW",4},{"rpcrt4.dll","RpcEpRegisterNoReplaceA",4},{"rpcrt4.dll","RpcEpRegisterNoReplaceW",4},
        {"rpcrt4.dll","RpcEpUnregister",3},{"rpcrt4.dll","RpcEpResolveBinding",2},{"rpcrt4.dll","RpcMgmtEpEltInqBegin",6},
        {"rpcrt4.dll","RpcMgmtInqIfIds",2},{"rpcrt4.dll","RpcMgmtInqStats",2},{"rpcrt4.dll","RpcCancelThread",1},{"rpcrt4.dll","RpcCancelThreadEx",2},
        {"rpcrt4.dll","RpcSmDestroyClientContext",1},{"rpcrt4.dll","RpcSsDestroyClientContext",1},
        {"rpcrt4.dll","I_RpcGetBuffer",1},{"rpcrt4.dll","I_RpcFreeBuffer",1},{"rpcrt4.dll","I_RpcSendReceive",1},{"rpcrt4.dll","I_RpcSend",1},
        {"rpcrt4.dll","I_RpcNegotiateTransferSyntax",1},{"rpcrt4.dll","I_RpcBindingInqLocalClientPID",2},{"rpcrt4.dll","I_RpcGetCurrentCallHandle",0},
        {"rpcrt4.dll","TowerConstruct",6},{"rpcrt4.dll","TowerExplode",6},
    };return table;
}
std::optional<std::uint32_t> WindowsServices::invoke_rpc_client(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const auto name=service.symbol;
    if(name.starts_with("NdrClientCall"))return invoke_ndr_client_call(state,memory,service);
    const WindowsCall arg(state,memory,service);const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto done=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    const bool wide=name.ends_with('W');
    const auto read=[&](std::uint64_t address)->std::u16string{
        if(!address)return {};
        if(wide)return read_utf16(memory,GuestAddress{address},32767);
        std::u16string text;for(const auto c:read_ansi(memory,address,32767))text.push_back(static_cast<unsigned char>(c));return text;
    };
    // RpcStringFree 釋放的字串：與 UuidToString 相同由客體 heap 配置，含結尾 NUL。
    const auto allocate_text=[&](std::u16string_view text)->std::uint64_t{
        const auto size=(text.size()+1)*(wide?2:1);const auto pointer=allocate_heap(memory,size);if(!pointer)return 0;
        for(std::size_t i=0;i<text.size();++i){if(wide)memory.store(GuestAddress{pointer+i*2},16,text[i]);else memory.store(GuestAddress{pointer+i},8,text[i]&0xffU);}
        if(wide)memory.store(GuestAddress{pointer+text.size()*2},16,0);else memory.store(GuestAddress{pointer+text.size()},8,0);
        return pointer;
    };
    try{
        if(name=="I_RpcExceptionFilter"){
            // 嚴重的處理器例外繼續往外搜尋（EXCEPTION_CONTINUE_SEARCH），其餘由 RpcExcept 處理（EXCEPTION_EXECUTE_HANDLER）。
            switch(static_cast<std::uint32_t>(arg(0))){
            case 0x80000002U:case 0x80000003U:case 0xc0000005U:case 0xc000001dU:case 0xc0000096U:case 0xc00000aaU:case 0xc00000fdU:case 0xc0000194U:return done(0);
            default:return done(1);
            }
        }
        if(name.starts_with("RpcStringBindingCompose")){
            const auto object=read(arg(0)),protocol=read(arg(1)),address=read(arg(2)),endpoint=read(arg(3)),options=read(arg(4));
            std::u16string text;if(!object.empty()){text+=object;text+=u'@';}
            if(!protocol.empty()){text+=protocol;text+=u':';}
            text+=address;
            if(!endpoint.empty() || !options.empty()){text+=u'[';text+=endpoint;if(!options.empty()){text+=u',';text+=options;}text+=u']';}
            if(!arg(5))return done(rpc_ok);
            const auto pointer=allocate_text(text);if(!pointer)return done(rpc_no_memory);
            memory.store(GuestAddress{arg(5)},bits,pointer);return done(rpc_ok);
        }
        if(name.starts_with("RpcStringBindingParse")){
            if(!arg(0))return done(rpc_invalid_string_binding);
            RpcBinding parsed;std::uint32_t error=0;
            if(!parse_binding(read(arg(0)),parsed,error) && error!=rpc_protseq_not_supported)return done(error);
            const std::array<std::pair<std::uint64_t,const std::u16string*>,5> outputs{{{arg(1),&parsed.object},{arg(2),&parsed.protocol},{arg(3),&parsed.address},{arg(4),&parsed.endpoint},{arg(5),&parsed.options}}};
            std::vector<std::uint64_t> allocated;
            for(const auto& [output,text]:outputs){if(!output)continue;const auto pointer=allocate_text(*text);
                if(!pointer){for(const auto value:allocated)(void)free_heap(memory,value,state);return done(rpc_no_memory);}allocated.push_back(pointer);memory.store(GuestAddress{output},bits,pointer);}
            return done(rpc_ok);
        }
        if(name.starts_with("RpcBindingFromStringBinding")){
            if(!arg(1))return done(rpc_invalid_parameter);memory.store(GuestAddress{arg(1)},bits,0);
            if(!arg(0))return done(rpc_invalid_string_binding);
            RpcBinding binding;std::uint32_t error=0;if(!parse_binding(read(arg(0)),binding,error))return done(error);
            const auto handle=allocate_heap(memory,16);if(!handle)return done(rpc_no_memory);
            runtime_.rpc_bindings.emplace(handle,std::move(binding));memory.store(GuestAddress{arg(1)},bits,handle);return done(rpc_ok);
        }
        if(name.starts_with("RpcBindingSetAuthInfo")){
            const auto found=runtime_.rpc_bindings.find(arg(0));if(found==runtime_.rpc_bindings.end())return done(rpc_invalid_binding);
            const auto level=static_cast<std::uint32_t>(arg(2)),authn=static_cast<std::uint32_t>(arg(3)),authz=static_cast<std::uint32_t>(arg(5));
            if(level>6)return done(rpc_unknown_authn_level);
            constexpr std::uint32_t services[]{0,9,10,14,16,0xffffffffU};
            if(std::find(std::begin(services),std::end(services),authn)==std::end(services))return done(rpc_unknown_authn_service);
            found->second.principal=read(arg(1));found->second.authn_level=level;found->second.authn_service=authn;found->second.authz_service=authz;
            found->second.identity=arg(4);found->second.authenticated=authn!=0;found->second.qos_set=false;
            // Ex 版本的 RPC_SECURITY_QOS｛Version, Capabilities, IdentityTracking, ImpersonationType｝保存供 RpcBindingInqAuthInfoEx 回報。
            if(name.starts_with("RpcBindingSetAuthInfoEx") && arg(6)){for(unsigned i=0;i<4;++i)found->second.qos[i]=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(6)+i*4},32));found->second.qos_set=true;}
            return done(rpc_ok);
        }
        const auto binding_text=[&](const RpcBinding& binding){
            // 與 RpcStringBindingCompose 相同的組字規則：[物件 UUID@]協定序列:位址[端點,選項]。
            std::u16string text;if(!binding.object.empty()){text+=binding.object;text+=u'@';}
            if(!binding.protocol.empty()){text+=binding.protocol;text+=u':';}
            text+=binding.address;
            if(!binding.endpoint.empty() || !binding.options.empty()){text+=u'[';text+=binding.endpoint;if(!binding.options.empty()){text+=u',';text+=binding.options;}text+=u']';}
            return text;
        };
        if(name=="UuidCreateNil"){if(!arg(0))return done(rpc_invalid_parameter);memory.write(GuestAddress{arg(0)},std::vector<std::uint8_t>(16));return done(rpc_ok);}
        if(name=="UuidHash"){
            // DCE uuid_hash：逐位元組累加兩個 mod 255 的和，NULL 視同 nil UUID。
            std::array<std::uint8_t,16> uuid{};if(arg(0))memory.read(GuestAddress{arg(0)},std::span(uuid));
            std::int32_t c0=0,c1=0;for(const auto byte:uuid){c0+=byte;c1+=c0;}
            std::int32_t x=-c1%255;if(x<0)x+=255;std::int32_t y=(c1-c0)%255;if(y<0)y+=255;
            if(arg(1))memory.store(GuestAddress{arg(1)},32,rpc_ok);return done(static_cast<std::uint32_t>(y*256+x));
        }
        if(name.starts_with("DceErrorInqText")){
            // 文字取自系統訊息表（FormatMessage），最多 DCE_C_ERROR_STRING_LEN（256）個字元；找不到時回 RPC_S_INVALID_ARG。
            if(!arg(1))return done(rpc_invalid_parameter);GuestScratch scratch(*this,memory,state);const auto buffer=scratch.allocate(512);if(!buffer)return done(rpc_no_memory);
            const auto length=nested_service(state,memory,"kernel32.dll","FormatMessageW",{0x1200,0,static_cast<std::uint32_t>(arg(0)),0,buffer,256,0});
            if(!length)return done(rpc_invalid_parameter);
            const auto text=read_utf16_counted(memory,GuestAddress{buffer},static_cast<std::size_t>(std::min<std::uint64_t>(length,255)));
            if(wide){auto bytes=utf16_bytes(text);memory.write(GuestAddress{arg(1)},bytes);}
            else {auto narrow=utf16_to_ansi(text);if(narrow.size()>255)narrow.resize(255);std::vector<std::uint8_t> bytes(narrow.begin(),narrow.end());bytes.push_back(0);memory.write(GuestAddress{arg(1)},bytes);}
            return done(rpc_ok);
        }
        if(name=="I_RpcAllocate")return done(allocate_heap(memory,std::max<std::uint64_t>(static_cast<std::uint32_t>(arg(0)),1)));
        if(name=="I_RpcFree"){if(arg(0))(void)free_heap(memory,arg(0),state);return done(0);}
        if(name=="I_RpcMapWin32Status")return done(static_cast<std::uint32_t>(arg(0))); // RPC_STATUS 即 Win32 錯誤碼。
        if(name.starts_with("RpcNetworkIsProtseqValid")){
            const auto text=read(arg(0));if(text.empty() || text.find_first_of(u":[]@")!=text.npos)return done(rpc_invalid_protseq);
            return done(find_protocol(text)?rpc_ok:rpc_protseq_not_supported);
        }
        if(name.starts_with("RpcNetworkInqProtseqs")){
            // RPC_PROTSEQ_VECTOR｛unsigned Count; 字串指標[Count]｝：向量與各字串都由 RpcProtseqVectorFree 釋放。
            if(!arg(0))return done(rpc_invalid_parameter);const auto count=std::size(rpc_protocols);
            const auto vector=allocate_heap(memory,unit+count*unit);if(!vector)return done(rpc_no_memory);memory.store(GuestAddress{vector},32,count);
            for(std::size_t i=0;i<count;++i){const auto text=allocate_text(rpc_protocols[i].name);if(!text){for(std::size_t j=0;j<i;++j)(void)free_heap(memory,memory.load(GuestAddress{vector+unit+j*unit},bits),state);(void)free_heap(memory,vector,state);return done(rpc_no_memory);}
                memory.store(GuestAddress{vector+unit+i*unit},bits,text);}
            memory.store(GuestAddress{arg(0)},bits,vector);return done(rpc_ok);
        }
        if(name.starts_with("RpcProtseqVectorFree") || name=="RpcBindingVectorFree" ||
           name=="RpcIfIdVectorFree" || name=="RpcMgmtStatsVectorFree"){
            const auto output=arg(0);
            if(!output)return done(rpc_invalid_parameter);
            const auto vector=memory.load(GuestAddress{output},bits);
            if(!vector)return done(rpc_ok);
            memory.check(GuestAddress{output},unit,Access::Write);
            // 統計值直接存於向量內。其他向量在 Count 後依客體指標寬度對齊，每個元素獨立配置。
            if(name!="RpcMgmtStatsVectorFree"){
                const auto count=static_cast<std::uint32_t>(memory.load(GuestAddress{vector},32));
                const auto bytes=(std::uint64_t{count}+1)*unit;
                const auto address_limit=x86_?std::uint64_t{UINT32_MAX}:UINT64_MAX;
                if(bytes-1>address_limit-vector)return done(rpc_invalid_parameter);
                memory.check(GuestAddress{vector},bytes,Access::Read);
                for(std::uint64_t i=0;i<count;++i){
                    const auto item=memory.load(GuestAddress{vector+(i+1)*unit},bits);
                    if(!item)continue;
                    if(name=="RpcBindingVectorFree")runtime_.rpc_bindings.erase(item);
                    (void)free_heap(memory,item,state);
                }
            }
            (void)free_heap(memory,vector,state);
            memory.store(GuestAddress{output},bits,0);
            return done(rpc_ok);
        }
        if(name=="RpcIfInqId"){
            // RPC_SERVER_INTERFACE／RPC_CLIENT_INTERFACE 的 InterfaceId（GUID 與主／次版本）緊接在 Length 之後，即 RPC_IF_ID。
            if(!arg(0) || !arg(1))return done(rpc_invalid_parameter);std::vector<std::uint8_t> id(20);memory.read(GuestAddress{arg(0)+4},id);memory.write(GuestAddress{arg(1)},id);return done(rpc_ok);
        }
        if(name=="RpcRaiseException"){
            // 與 RpcRaiseException 相同以不可繼續的例外丟出狀態碼。
            start_callbacks(state,memory,{{resolve("kernel32.dll","RaiseException").value,{static_cast<std::uint32_t>(arg(0)),1,0,0}}},Continuation::Return,0);return std::nullopt;
        }
        // 伺服器端呼叫內容：沙箱內沒有 RPC 伺服器呼叫，NULL（目前呼叫）回 RPC_S_NO_CALL_ACTIVE，用戶端 binding 不是伺服器端 binding。
        if(name=="RpcRevertToSelf" || name=="RpcMgmtWaitServerListen")return done(name=="RpcRevertToSelf"?rpc_no_call_active:rpc_not_listening);
        if(name=="RpcImpersonateClient" || name=="RpcRevertToSelfEx" || name.starts_with("RpcBindingInqAuthClient") || name=="RpcBindingServerFromClient"){
            if(name=="RpcBindingServerFromClient" && arg(1))memory.store(GuestAddress{arg(1)},bits,0);
            if(!arg(0))return done(rpc_no_call_active);
            return done(runtime_.rpc_bindings.contains(arg(0))?rpc_wrong_kind_of_binding:rpc_invalid_binding);
        }
        if(name=="RpcMgmtIsServerListening"){
            // 本程序沒有在監聽；遠端伺服器在沙箱內不可連線，與連線失敗相同回 RPC_S_NOT_LISTENING。
            if(arg(0) && !runtime_.rpc_bindings.contains(arg(0)))return done(rpc_invalid_binding);return done(rpc_not_listening);
        }
        if(name=="RpcBindingCopy" || name.starts_with("RpcBindingToStringBinding") || name=="RpcBindingInqObject" || name=="RpcBindingSetObject" ||
           name=="RpcBindingReset" || name=="RpcMgmtSetComTimeout" || name=="RpcMgmtInqComTimeout" ||
           name=="I_RpcBindingInqTransportType" || name=="RpcBindingSetOption" ||
           name=="RpcBindingInqOption" || name.starts_with("RpcBindingInqAuthInfo")){
            const auto found=runtime_.rpc_bindings.find(arg(0));if(found==runtime_.rpc_bindings.end())return done(rpc_invalid_binding);auto& binding=found->second;
            if(name=="RpcBindingCopy"){
                if(!arg(1))return done(rpc_invalid_parameter);const auto handle=allocate_heap(memory,16);if(!handle)return done(rpc_no_memory);
                runtime_.rpc_bindings.emplace(handle,binding);memory.store(GuestAddress{arg(1)},bits,handle);return done(rpc_ok);
            }
            if(name.starts_with("RpcBindingToStringBinding")){
                if(!arg(1))return done(rpc_invalid_parameter);const auto text=allocate_text(binding_text(binding));if(!text)return done(rpc_no_memory);
                memory.store(GuestAddress{arg(1)},bits,text);return done(rpc_ok);
            }
            if(name=="RpcBindingInqObject"){
                if(!arg(1))return done(rpc_invalid_parameter);security::Guid uuid{};if(!binding.object.empty())uuid=sddl_guid(utf16_to_utf8(binding.object));
                memory.write(GuestAddress{arg(1)},std::span(uuid));return done(rpc_ok);
            }
            if(name=="RpcBindingSetObject"){
                security::Guid uuid{};if(arg(1))memory.read(GuestAddress{arg(1)},std::span(uuid));
                binding.object=std::all_of(uuid.begin(),uuid.end(),[](std::uint8_t b){return !b;})?std::u16string{}:utf8_to_utf16(sddl_guid_text(uuid));return done(rpc_ok);
            }
            if(name=="RpcBindingReset"){binding.endpoint.clear();return done(rpc_ok);} // 動態端點於下次呼叫重新解析。
            if(name=="RpcMgmtSetComTimeout"){const auto timeout=static_cast<std::uint32_t>(arg(1));if(timeout>10)return done(rpc_invalid_timeout);binding.com_timeout=timeout;return done(rpc_ok);}
            if(name=="RpcMgmtInqComTimeout"){
                if(!arg(1))return done(rpc_invalid_parameter);
                memory.store(GuestAddress{arg(1)},32,binding.com_timeout);
                return done(rpc_ok);
            }
            if(name=="I_RpcBindingInqTransportType"){
                if(!arg(1))return done(rpc_invalid_parameter);
                const auto* protocol=find_protocol(binding.protocol);
                if(!protocol)return done(rpc_protseq_not_supported);
                memory.store(GuestAddress{arg(1)},32,static_cast<std::uint32_t>(protocol->transport));
                return done(rpc_ok);
            }
            if(name=="RpcBindingSetOption" || name=="RpcBindingInqOption"){
                constexpr std::uint32_t dont_linger=13, max_options=17, cannot_support=1764;
                const auto option=static_cast<std::uint32_t>(arg(1));
                if(!option || option>=max_options)return done(rpc_invalid_parameter);
                const auto* protocol=find_protocol(binding.protocol);
                if(!protocol)return done(rpc_protseq_not_supported);
                if(option==dont_linger && protocol->transport==RpcTransport::datagram)return done(cannot_support);
                if(name=="RpcBindingSetOption"){
                    binding.settings[option]=arg(2);
                    return done(rpc_ok);
                }
                const auto output=arg(2);
                if(!output)return done(rpc_invalid_parameter);
                const auto setting=binding.settings.find(option);
                // 未指定呼叫逾時、回呼、旗標或傳送緩衝區覆寫時為零。
                // 舊的訊息佇列／HTTP 選項若未設定，依該 binding 的傳輸能力回報。
                if(setting==binding.settings.end() && option<9 && option!=5 && protocol->name!=u"ncacn_http")
                    return done(cannot_support);
                memory.store(GuestAddress{output},bits,setting==binding.settings.end()?0:setting->second);
                return done(rpc_ok);
            }
            // RpcBindingInqAuthInfo(Ex)：回報 SetAuthInfo(Ex) 保存的認證資訊；未設定認證時回 RPC_S_BINDING_HAS_NO_AUTH。
            if(!binding.authenticated)return done(rpc_no_auth);
            if(arg(1)){const auto text=allocate_text(binding.principal);if(!text)return done(rpc_no_memory);memory.store(GuestAddress{arg(1)},bits,text);}
            if(arg(2))memory.store(GuestAddress{arg(2)},32,binding.authn_level);if(arg(3))memory.store(GuestAddress{arg(3)},32,binding.authn_service);
            if(arg(4))memory.store(GuestAddress{arg(4)},bits,binding.identity);if(arg(5))memory.store(GuestAddress{arg(5)},32,binding.authz_service);
            if(name.starts_with("RpcBindingInqAuthInfoEx") && arg(7)){
                if(static_cast<std::uint32_t>(arg(6))!=1)return done(rpc_invalid_parameter);
                const std::array<std::uint32_t,4> qos=binding.qos_set?binding.qos:std::array<std::uint32_t,4>{1,0,0,0};
                for(unsigned i=0;i<4;++i)memory.store(GuestAddress{arg(7)+i*4},32,qos[i]);
            }
            return done(rpc_ok);
        }
        if(name=="RpcBindingFree"){
            if(!arg(0))return done(rpc_invalid_binding);
            const auto handle=memory.load(GuestAddress{arg(0)},bits);const auto found=runtime_.rpc_bindings.find(handle);
            if(found==runtime_.rpc_bindings.end())return done(rpc_invalid_binding);
            runtime_.rpc_bindings.erase(found);(void)free_heap(memory,handle,state);memory.store(GuestAddress{arg(0)},bits,0);return done(rpc_ok);
        }
        if(name.starts_with("RpcServerInqCallAttributes")){
            // 沙箱內沒有 RPC 伺服器呼叫：NULL 表示「目前呼叫」而不存在；用戶端 binding 屬錯誤種類。
            if(!arg(1))return done(rpc_invalid_parameter);
            if(!arg(0))return done(rpc_no_call_active);
            return done(runtime_.rpc_bindings.contains(arg(0))?rpc_wrong_kind:rpc_invalid_binding);
        }
        // ---- 非同步呼叫狀態 ----
        // RPC_ASYNC_STATE：Size、Signature、Lock、Flags、StubInfo、UserInfo、RuntimeInfo、Event、NotificationType、通知聯集、Reserved[4]；
        // x86 為 68 位元組、x64 為 112 位元組。初始化寫入簽章並清除執行階段欄位，其餘由應用程式設定。
        // 沙箱內沒有可啟動的非同步呼叫（NdrAsyncClientCall 未提供），所以已初始化的狀態都沒有進行中的呼叫：回 RPC_S_INVALID_ASYNC_CALL。
        constexpr std::uint32_t async_signature=0x43595341U,invalid_async_handle=1914,invalid_async_call=1915;
        if(name=="RpcAsyncInitializeHandle"){
            if(!arg(0) || static_cast<std::uint32_t>(arg(1))!=(x86_?68U:112U))return done(rpc_invalid_parameter);
            memory.store(GuestAddress{arg(0)},32,static_cast<std::uint32_t>(arg(1)));memory.store(GuestAddress{arg(0)+4},32,async_signature);
            memory.store(GuestAddress{arg(0)+8},32,0);memory.store(GuestAddress{arg(0)+12},32,0);
            memory.store(GuestAddress{arg(0)+16},bits,0);memory.store(GuestAddress{arg(0)+16+2*unit},bits,0); // StubInfo、RuntimeInfo
            return done(rpc_ok);
        }
        if(name.starts_with("RpcAsync") || name=="I_RpcAsyncAbortCall"){
            if(!arg(0) || memory.load(GuestAddress{arg(0)+4},32)!=async_signature)return done(invalid_async_handle);
            return done(invalid_async_call);
        }
        // ---- 伺服器介面登錄 ----
        // RPC_SERVER_INTERFACE 的 InterfaceId（GUID＋主／次版本，即 RPC_IF_ID）在 Length 之後。登錄表每個程序一份；
        // 沙箱內沒有可監聽的伺服器傳輸（UseProtseq 一律不支援），所以已登錄的介面不會收到呼叫，Listen 回 RPC_S_NO_PROTSEQS_REGISTERED。
        struct ServerInterface {std::array<std::uint8_t,20> id{};std::array<std::uint8_t,16> type{};std::uint64_t epv{};};
        static std::mutex server_guard;static std::map<const WindowsServices*,std::vector<ServerInterface>> server_tables;
        const auto read_id=[&](std::uint64_t spec){std::array<std::uint8_t,20> id{};memory.read(GuestAddress{spec+4},id);return id;};
        const auto read_type=[&](std::uint64_t uuid){std::array<std::uint8_t,16> type{};if(uuid)memory.read(GuestAddress{uuid},type);return type;};
        constexpr std::uint32_t type_already_registered=1712,unknown_mgr_type=1716,unknown_if=1717,no_protseqs=1714,no_bindings=1718,ept_cant_perform=1752;
        if(name.starts_with("RpcServerRegisterIf")){
            if(!arg(0))return done(rpc_invalid_parameter);
            ServerInterface item{read_id(arg(0)),read_type(arg(1)),arg(2)};
            const std::lock_guard lock(server_guard);auto& table=server_tables[this];
            if(std::any_of(table.begin(),table.end(),[&](const ServerInterface& e){return e.id==item.id && e.type==item.type;}))return done(type_already_registered);
            table.push_back(item);return done(rpc_ok);
        }
        if(name.starts_with("RpcServerUnregisterIf")){
            // IfSpec 為 NULL 移除全部介面；MgrTypeUuid 為 NULL 移除該介面的全部管理員型別。
            const std::lock_guard lock(server_guard);auto& table=server_tables[this];
            const auto id=arg(0)?read_id(arg(0)):std::array<std::uint8_t,20>{};const auto type=read_type(arg(1));
            const auto before=table.size();
            if(arg(0) && std::none_of(table.begin(),table.end(),[&](const ServerInterface& e){return e.id==id;}))return done(unknown_if);
            std::erase_if(table,[&](const ServerInterface& e){return (!arg(0) || e.id==id) && (!arg(1) || e.type==type);});
            return done(table.size()==before && arg(1)?unknown_mgr_type:rpc_ok);
        }
        if(name.starts_with("RpcServerUseProtseq")){
            const auto protocol=read(arg(0));if(protocol.empty())return done(rpc_invalid_parameter);
            return done(find_protocol(protocol)?rpc_protseq_not_supported:rpc_invalid_protseq);
        }
        if(name=="RpcServerListen")return done(no_protseqs);
        if(name=="RpcMgmtStopServerListening"){if(arg(0) && !runtime_.rpc_bindings.contains(arg(0)))return done(rpc_invalid_binding);return done(rpc_not_listening);}
        if(name=="RpcServerInqBindings"){if(!arg(0))return done(rpc_invalid_parameter);memory.store(GuestAddress{arg(0)},bits,0);return done(no_bindings);}
        if(name.starts_with("RpcServerRegisterAuthInfo")){
            // 只記錄可接受的驗證服務；沒有伺服器傳輸，因此不會用到。
            constexpr std::uint32_t services[]{0,9,10,14,16,0xffffffffU};
            return done(std::find(std::begin(services),std::end(services),static_cast<std::uint32_t>(arg(1)))==std::end(services)?rpc_unknown_authn_service:rpc_ok);
        }
        // ---- 端點對應器：沙箱內沒有 RpcSs 端點對應服務 ----
        if(name.starts_with("RpcEpRegister") || name=="RpcEpUnregister"){if(!arg(0) || !arg(1))return done(rpc_invalid_parameter);return done(ept_cant_perform);}
        if(name=="RpcEpResolveBinding"){
            const auto found=runtime_.rpc_bindings.find(arg(0));if(found==runtime_.rpc_bindings.end())return done(rpc_invalid_binding);
            return done(found->second.endpoint.empty()?ept_not_registered:rpc_ok); // 已有端點時不需查詢
        }
        if(name=="RpcMgmtEpEltInqBegin"){
            if(!arg(5) || static_cast<std::uint32_t>(arg(1))>3)return done(rpc_invalid_parameter);memory.store(GuestAddress{arg(5)},bits,0);
            if(arg(0) && !runtime_.rpc_bindings.contains(arg(0)))return done(rpc_invalid_binding);return done(ept_cant_perform);
        }
        // ---- 管理查詢：NULL binding 表示本程序的伺服器 ----
        if(name=="RpcMgmtInqIfIds" || name=="RpcMgmtInqStats"){
            if(!arg(1))return done(rpc_invalid_parameter);memory.store(GuestAddress{arg(1)},bits,0);
            if(arg(0))return done(runtime_.rpc_bindings.contains(arg(0))?rpc_server_unavailable:rpc_invalid_binding);
            if(name=="RpcMgmtInqStats"){
                // RPC_STATS_VECTOR｛Count, Stats[]｝：收到呼叫、送出呼叫、收到封包、送出封包，沒有伺服器傳輸所以都是 0；以 RpcMgmtStatsVectorFree 釋放。
                const auto vector=allocate_heap(memory,20);if(!vector)return done(rpc_no_memory);
                memory.store(GuestAddress{vector},32,4);for(unsigned i=0;i<4;++i)memory.store(GuestAddress{vector+4+i*4},32,0);
                memory.store(GuestAddress{arg(1)},bits,vector);return done(rpc_ok);
            }
            // RPC_IF_ID_VECTOR｛Count, RPC_IF_ID* IfId[]｝，與 RpcIfIdVectorFree 的版面一致（項目從第二個指標寬度起）。
            std::vector<std::array<std::uint8_t,20>> ids;
            {const std::lock_guard lock(server_guard);for(const auto& e:server_tables[this])if(std::find(ids.begin(),ids.end(),e.id)==ids.end())ids.push_back(e.id);}
            const auto vector=allocate_heap(memory,unit*(ids.size()+1));if(!vector)return done(rpc_no_memory);
            memory.store(GuestAddress{vector},bits,0);memory.store(GuestAddress{vector},32,ids.size());
            for(std::size_t i=0;i<ids.size();++i){
                const auto item=allocate_heap(memory,20);
                if(!item){for(std::size_t j=0;j<i;++j)(void)free_heap(memory,memory.load(GuestAddress{vector+(j+1)*unit},bits),state);(void)free_heap(memory,vector,state);return done(rpc_no_memory);}
                memory.write(GuestAddress{item},ids[i]);memory.store(GuestAddress{vector+(i+1)*unit},bits,item);
            }
            memory.store(GuestAddress{arg(1)},bits,vector);return done(rpc_ok);
        }
        // 呼叫都是同步完成，沒有可取消的進行中呼叫；取消為無事可做。
        if(name.starts_with("RpcCancelThread"))return done(arg(0)?rpc_ok:6U);
        if(name=="RpcSmDestroyClientContext" || name=="RpcSsDestroyClientContext"){
            // 沒有連線成功的呼叫，也就不會有用戶端內容 handle：NULL 內容為 RPC_X_SS_IN_NULL_CONTEXT，其餘為 RPC_X_SS_CONTEXT_MISMATCH（ERROR_INVALID_HANDLE）。
            const std::uint32_t status=!arg(0)?rpc_invalid_parameter:memory.load(GuestAddress{arg(0)},bits)?6U:rpc_null_context;
            if(name=="RpcSmDestroyClientContext")return done(status);
            start_callbacks(state,memory,{{resolve("kernel32.dll","RaiseException").value,{status,1,0,0}}},Continuation::Return,0);return std::nullopt; // Ss 版以例外回報
        }
        // ---- 訊息層：RPC_MESSAGE｛Handle, DataRepresentation, Buffer, BufferLength, ProcNum, TransferSyntax, RpcInterfaceInformation, …｝ ----
        const auto message_field=[&](unsigned field)->std::uint64_t{ // 0 Handle、2 Buffer、3 BufferLength、5 TransferSyntax、6 RpcInterfaceInformation
            constexpr std::array<std::uint8_t,7> x86_offsets{0,4,8,12,16,20,24},x64_offsets{0,8,16,24,28,32,40};
            return arg(0)+(x86_?x86_offsets:x64_offsets)[field];
        };
        if(name=="I_RpcGetBuffer" || name=="I_RpcFreeBuffer" || name=="I_RpcSendReceive" || name=="I_RpcSend" || name=="I_RpcNegotiateTransferSyntax"){
            if(!arg(0))return done(rpc_invalid_parameter);
            if(name=="I_RpcFreeBuffer"){const auto buffer=memory.load(GuestAddress{message_field(2)},bits);if(buffer)(void)free_heap(memory,buffer,state);memory.store(GuestAddress{message_field(2)},bits,0);return done(rpc_ok);}
            const auto found=runtime_.rpc_bindings.find(memory.load(GuestAddress{message_field(0)},bits));
            if(found==runtime_.rpc_bindings.end())return done(rpc_invalid_binding);
            if(name=="I_RpcGetBuffer"){
                const auto length=memory.load(GuestAddress{message_field(3)},32);const auto buffer=allocate_heap(memory,std::max<std::uint64_t>(length,1));
                if(!buffer)return done(rpc_no_memory);memory.store(GuestAddress{message_field(2)},bits,buffer);return done(rpc_ok);
            }
            if(name=="I_RpcNegotiateTransferSyntax"){
                // 只有 NDR 2.0：TransferSyntax 指向介面描述（RPC_CLIENT_INTERFACE）中 InterfaceId 之後的 TransferSyntax。
                const auto info=memory.load(GuestAddress{message_field(6)},bits);if(!info)return done(rpc_invalid_parameter);
                memory.store(GuestAddress{message_field(5)},bits,info+24);return done(rpc_ok);
            }
            // 與 NdrClientCall 相同：沒有可連線的 RPC 伺服器。
            return done(found->second.endpoint.empty()?ept_not_registered:rpc_server_unavailable);
        }
        if(name=="I_RpcBindingInqLocalClientPID"){
            if(!arg(1))return done(rpc_invalid_parameter);if(!arg(0))return done(rpc_no_call_active);
            return done(runtime_.rpc_bindings.contains(arg(0))?rpc_wrong_kind_of_binding:rpc_invalid_binding);
        }
        if(name=="I_RpcGetCurrentCallHandle")return done(0); // 本執行緒沒有正在處理的伺服器呼叫
        // ---- 通訊協定塔（DCE 端點對應器格式）----
        // twr_t｛tower_length, octets｝；octets＝樓層數（16 位元小端）＋各樓層｛左側長度、左側、右側長度、右側｝。
        // 第 1、2 層是介面與傳輸語法（0x0d＋UUID＋主版本｜次版本），第 3 層是 RPC 協定（連線 0x0b／非連線 0x0a，次版本 0），
        // 第 4 層是端點（TCP 0x07／UDP 0x08／HTTP 0x1f：大端埠號；SMB 0x0f：管道名稱字串），第 5 層是位址（IP 0x09：4 位元組；NetBIOS 0x11：主機名稱字串）。
        // 限制：只支援 ncacn_ip_tcp、ncadg_ip_udp、ncacn_http、ncacn_np；IP 位址只接受點分十進位 IPv4。
        struct TowerKind {std::string_view protseq;std::uint8_t rpc,endpoint,address;bool strings;};
        constexpr TowerKind tower_kinds[]{{"ncacn_ip_tcp",0x0b,0x07,0x09,false},{"ncadg_ip_udp",0x0a,0x08,0x09,false},{"ncacn_http",0x0b,0x1f,0x09,false},{"ncacn_np",0x0b,0x0f,0x11,true}};
        constexpr std::uint32_t invalid_net_addr=1707;
        if(name=="TowerConstruct"){
            if(!arg(0) || !arg(1) || !arg(2) || !arg(5))return done(rpc_invalid_parameter);memory.store(GuestAddress{arg(5)},bits,0);
            const auto protseq=read_ansi(memory,arg(2),256),endpoint=arg(3)?read_ansi(memory,arg(3),1024):std::string{},address=arg(4)?read_ansi(memory,arg(4),1024):std::string{};
            const TowerKind* kind=nullptr;for(const auto& k:tower_kinds)if(k.protseq==protseq)kind=&k;
            if(!kind)return done(find_protocol(utf8_to_utf16(protseq))?rpc_protseq_not_supported:rpc_invalid_protseq);
            std::vector<std::uint8_t> octets{5,0};
            const auto floor=[&](std::span<const std::uint8_t> lhs,std::span<const std::uint8_t> rhs){
                octets.push_back(static_cast<std::uint8_t>(lhs.size()));octets.push_back(static_cast<std::uint8_t>(lhs.size()>>8));octets.insert(octets.end(),lhs.begin(),lhs.end());
                octets.push_back(static_cast<std::uint8_t>(rhs.size()));octets.push_back(static_cast<std::uint8_t>(rhs.size()>>8));octets.insert(octets.end(),rhs.begin(),rhs.end());
            };
            for(const auto syntax:{arg(0),arg(1)}){
                std::array<std::uint8_t,20> id{};memory.read(GuestAddress{syntax},id);
                std::array<std::uint8_t,19> lhs{};lhs[0]=0x0d;std::copy(id.begin(),id.begin()+18,lhs.begin()+1);floor(lhs,std::span(id).subspan(18,2));
            }
            const std::array<std::uint8_t,1> rpc{kind->rpc};const std::array<std::uint8_t,2> minor{0,0};floor(rpc,minor);
            const std::array<std::uint8_t,1> endpoint_id{kind->endpoint},address_id{kind->address};
            const auto with_nul=[](const std::string& text){std::vector<std::uint8_t> b(text.begin(),text.end());b.push_back(0);return b;};
            if(kind->strings){floor(endpoint_id,with_nul(endpoint));floor(address_id,with_nul(address));}
            else{
                unsigned long port=0;if(!endpoint.empty()){char* end=nullptr;port=std::strtoul(endpoint.c_str(),&end,10);if(*end || port>65535)return done(rpc_invalid_parameter);}
                const std::array<std::uint8_t,2> port_bytes{static_cast<std::uint8_t>(port>>8),static_cast<std::uint8_t>(port)};floor(endpoint_id,port_bytes);
                std::array<std::uint8_t,4> ip{};
                if(!address.empty()){
                    unsigned parts[4]{};char tail=0;
                    if(std::sscanf(address.c_str(),"%u.%u.%u.%u%c",&parts[0],&parts[1],&parts[2],&parts[3],&tail)!=4)return done(invalid_net_addr);
                    for(unsigned i=0;i<4;++i){if(parts[i]>255)return done(invalid_net_addr);ip[i]=static_cast<std::uint8_t>(parts[i]);}
                }
                floor(address_id,ip);
            }
            const auto tower=allocate_heap(memory,4+octets.size());if(!tower)return done(rpc_no_memory);
            memory.store(GuestAddress{tower},32,octets.size());memory.write(GuestAddress{tower+4},octets);memory.store(GuestAddress{arg(5)},bits,tower);return done(rpc_ok);
        }
        if(name=="TowerExplode"){
            if(!arg(0))return done(rpc_invalid_parameter);
            for(unsigned i=3;i<6;++i)if(arg(i))memory.store(GuestAddress{arg(i)},bits,0);
            const auto length=memory.load(GuestAddress{arg(0)},32);if(length<2 || length>65536)return done(ept_not_registered);
            std::vector<std::uint8_t> octets(length);memory.read(GuestAddress{arg(0)+4},octets);
            std::size_t at=2;std::vector<std::pair<std::vector<std::uint8_t>,std::vector<std::uint8_t>>> floors;
            const auto take=[&](std::vector<std::uint8_t>& out){if(at+2>octets.size())return false;const std::size_t n=octets[at]|(std::size_t{octets[at+1]}<<8);at+=2;if(at+n>octets.size())return false;out.assign(octets.begin()+static_cast<std::ptrdiff_t>(at),octets.begin()+static_cast<std::ptrdiff_t>(at+n));at+=n;return true;};
            const unsigned count=octets[0]|(unsigned{octets[1]}<<8);
            for(unsigned i=0;i<count;++i){std::vector<std::uint8_t> lhs,rhs;if(!take(lhs) || !take(rhs))return done(ept_not_registered);floors.emplace_back(std::move(lhs),std::move(rhs));}
            if(floors.size()<3)return done(ept_not_registered);
            for(unsigned i=0;i<2;++i){
                const auto& [lhs,rhs]=floors[i];if(lhs.size()!=19 || lhs[0]!=0x0d || rhs.size()!=2)return done(ept_not_registered);
                if(const auto out=arg(i+1)){std::array<std::uint8_t,20> id{};std::copy(lhs.begin()+1,lhs.end(),id.begin());id[18]=rhs[0];id[19]=rhs[1];memory.write(GuestAddress{out},id);}
            }
            if(floors.size()<5 || floors[2].first.size()!=1 || floors[3].first.size()!=1 || floors[4].first.size()!=1)return done(ept_not_registered);
            const TowerKind* kind=nullptr;
            for(const auto& k:tower_kinds)if(floors[2].first[0]==k.rpc && floors[3].first[0]==k.endpoint && floors[4].first[0]==k.address)kind=&k;
            if(!kind)return done(ept_not_registered);
            const auto text_of=[](const std::vector<std::uint8_t>& b){std::string t(b.begin(),b.end());if(const auto z=t.find('\0');z!=t.npos)t.resize(z);return t;};
            std::string endpoint,address;
            if(kind->strings){endpoint=text_of(floors[3].second);address=text_of(floors[4].second);}
            else{
                if(floors[3].second.size()!=2 || floors[4].second.size()!=4)return done(ept_not_registered);
                endpoint=std::to_string((unsigned{floors[3].second[0]}<<8)|floors[3].second[1]);
                const auto& ip=floors[4].second;address=std::to_string(ip[0])+"."+std::to_string(ip[1])+"."+std::to_string(ip[2])+"."+std::to_string(ip[3]);
            }
            // 字串以 RpcStringFree 釋放（客體 heap、含結尾 NUL）。
            const auto store_text=[&](unsigned index,std::string_view text)->bool{
                if(!arg(index))return true;const auto pointer=allocate_heap(memory,text.size()+1);if(!pointer)return false;
                std::vector<std::uint8_t> b(text.begin(),text.end());b.push_back(0);memory.write(GuestAddress{pointer},b);memory.store(GuestAddress{arg(index)},bits,pointer);return true;
            };
            if(!store_text(3,kind->protseq) || !store_text(4,endpoint) || !store_text(5,address))return done(rpc_no_memory);
            return done(rpc_ok);
        }
    }catch(const MemoryFault&){return done(rpc_invalid_parameter);}
    catch(const SddlError&){return done(rpc_invalid_string_uuid);}
    throw HostCallFault("未知的 RPC 用戶端服務");
}
// NdrClientCall2／3：解析 Oicf 程序標頭取得 binding handle（明確參數或 MIDL_STUB_DESC 的隱含 handle）。沙箱內沒有 RPC 伺服器，
// 連線必定失敗：binding 有端點時為 RPC_S_SERVER_UNAVAILABLE，沒有端點（需端點對應器）時為 EPT_S_NOT_REGISTERED。
// 程序宣告了 [comm_status] 時把狀態寫入該參數（或作為回傳值），否則與 RpcRaiseException 相同以不可繼續例外丟出。
// NdrClientCall3 的 ProcFormatString 是 DCE 語法的 Oicf 字串（NDR64 另存於 pSyntaxInfo）。
std::optional<std::uint32_t> WindowsServices::invoke_ndr_client_call(GuestState& entry_state,GuestMemory& entry_memory,const WindowsServiceDescriptor& service){
    return service_callback::invoke<std::optional<std::uint32_t>>(
        this,threads_.current,entry_state,entry_memory,"NdrClientCall",
        [this](GuestState& state,GuestMemory& memory,std::uint64_t target,std::vector<std::uint64_t> args,std::uint64_t id){
            start_callbacks(state,memory,{{target,std::move(args)}},Continuation::NestedResult,id);
        },
        [this,service](GuestState& state,GuestMemory& memory)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(state,memory,service);const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
            const bool third=service.symbol=="NdrClientCall3";
            std::uint64_t descriptor=0,format=0,procedure=0;
            if(third){
                // MIDL_STUBLESS_PROXY_INFO：pStubDesc、ProcFormatString、FormatStringOffset。
                const auto info=call(0);procedure=call(1);descriptor=memory.load(GuestAddress{info},bits);
                format=memory.load(GuestAddress{info+unit},bits)+memory.load(GuestAddress{memory.load(GuestAddress{info+2*unit},bits)+procedure*2},16);
            }else{descriptor=call(0);format=call(1);}
            // 格式字串的堆疊位移以第一個程序參數為 0：x64 的程序參數接在固定參數後以變動參數傳入（第 3 或 2 個起），
            // Win32 的 NdrClientCall2 第三個參數則是指向呼叫者堆疊上第一個程序參數的指標。
            const unsigned first=third?3U:2U;
            const auto parameter=[&](std::uint64_t offset)->std::uint64_t{
                if(!x86_)return call(static_cast<unsigned>(first+offset/8));
                return memory.load(GuestAddress{call(2)+offset},32);
            };
            const auto byte=[&](std::uint64_t at){return static_cast<std::uint8_t>(memory.load(GuestAddress{at},8));};
            const auto word=[&](std::uint64_t at){return static_cast<std::uint16_t>(memory.load(GuestAddress{at},16));};
            const auto handle_type=byte(format),oi_flags=byte(format+1);std::uint64_t at=format+2;
            if(oi_flags&0x08U)at+=4; // rpc_flags
            const auto proc_number=word(at);at+=4; // proc_num、stack_size
            if(!third)procedure=proc_number;
            std::uint32_t status=0;std::uint64_t binding=0;
            const auto stub=[&](unsigned offset){return memory.load(GuestAddress{descriptor+offset},bits);};
            const auto implicit=stub(3*unit); // IMPLICIT_HANDLE_INFO
            std::uint64_t unbind=0,unbind_object=0;
            if(handle_type==0){
                const auto kind=byte(at),flags=byte(at+1);const auto offset=word(at+2);
                if(kind==0x32U){binding=parameter(offset);if(flags&0x80U)binding=binding?memory.load(GuestAddress{binding},bits):0;}
                else if(kind==0x30U){
                    // 內容 handle 只能由成功的呼叫建立；沙箱內沒有伺服器，NULL 內容回報 RPC_X_SS_IN_NULL_CONTEXT。
                    auto context=parameter(offset);if(flags&0x80U)context=context?memory.load(GuestAddress{context},bits):0;
                    status=context?rpc_invalid_binding:rpc_null_context;
                }else if(kind==0x31U){
                    // 自訂 binding：以 GENERIC_BINDING_ROUTINE_PAIR 的 bind 取得 handle，呼叫結束後 unbind。
                    const auto pair=stub(5*unit)+byte(at+4)*2*unit;auto object=parameter(offset);
                    if(flags&0x80U)object=memory.load(GuestAddress{object},(flags&0x0fU)==8?64:(flags&0x0fU)==2?16:(flags&0x0fU)==1?8:32);
                    binding=co_await service_callback::call_value(memory.load(GuestAddress{pair},bits),{object});
                    unbind=memory.load(GuestAddress{pair+unit},bits);unbind_object=object;
                }else status=rpc_invalid_binding;
            }else if(handle_type==0x32U)binding=implicit?memory.load(GuestAddress{implicit},bits):0;
            else if(handle_type==0x33U)binding=0; // 自動 handle：由名稱服務尋找伺服器
            else if(handle_type==0x31U){
                // 隱含自訂 binding：GENERIC_BINDING_INFO {pObj, Size, pfnBind, pfnUnbind}。
                const auto object=memory.load(GuestAddress{implicit},bits);
                binding=co_await service_callback::call_value(memory.load(GuestAddress{implicit+2*unit},bits),{object});
                unbind=memory.load(GuestAddress{implicit+3*unit},bits);unbind_object=object;
            }else status=rpc_invalid_binding;
            if(!status){
                if(handle_type==0x33U)status=ept_not_registered;
                else if(const auto found=runtime_.rpc_bindings.find(binding);found==runtime_.rpc_bindings.end())status=rpc_invalid_binding;
                else status=found->second.endpoint.empty()?ept_not_registered:rpc_server_unavailable;
            }
            if(unbind)(void)co_await service_callback::call(unbind,{unbind_object,binding});
            std::int16_t comm=-1;
            // MIDL_STUB_DESC::CommFaultOffsets（x64 位移 96、Win32 位移 52）：每個程序 {CommOffset, FaultOffset}，-1 無、-2 為回傳值。
            const auto comm_table=stub(x86_?52U:96U);
            if((oi_flags&0x20U) && comm_table)comm=static_cast<std::int16_t>(word(comm_table+procedure*4));
            if(comm==-2){call.return_to(state,status);co_return std::nullopt;}
            if(comm>=0){const auto target=parameter(static_cast<std::uint64_t>(comm));if(target)memory.store(GuestAddress{target},32,status);call.return_to(state,0);co_return std::nullopt;}
            GuestState caller=state;call.return_to(caller,0);begin_exception(caller,memory,status,1,{});state=caller;co_return std::nullopt;
        });
}
}
