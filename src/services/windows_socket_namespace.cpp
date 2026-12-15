#include "ansi_codepage.hpp"
#include "x64arm/windows_services.hpp"
#include "iphelper_legacy.hpp"
#include "x64arm/socket_namespace.hpp"
#include "x64arm/registry_store.hpp"
#include "x64arm/unicode.hpp"
#include "token_elevation.hpp"
#include "socket_database.hpp"
#include <algorithm>
#include <stdexcept>
#include <tuple>
#include <cstdio>
#include <cstdlib>

namespace x64arm {
namespace {
using namespace socket_namespace;
struct Error{std::uint32_t code;};
void require(std::uint32_t error){if(error)throw Error{error};}
std::uint32_t registry_error(std::uint32_t code){return code==5?10013:code==8?8:code?10107:0;}
struct Transaction {
    RegistryState& state;RegistryTransaction native;RegistryState previous;bool committed{};
    Transaction(RegistryState& s,const std::filesystem::path& path):state(s),native(s,path),previous(s){require(registry_error(native.error));}
    ~Transaction(){if(!committed)state=std::move(previous);}
    void commit(){require(registry_error(native.commit()));committed=true;}
};
constexpr std::uint32_t query_flags=0xbfff; // 回傳欄位、階層、清快取及服務地址；未安裝外部 provider 不虛構結果。
}
std::optional<std::uint32_t> WindowsServices::invoke_socket_namespace(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& descriptor){
    const WindowsCall call(state,memory,descriptor);const auto symbol=descriptor.symbol;auto& network=runtime_.network;const bool wide=symbol.ends_with('W');const unsigned unit=x86_?4:8;const std::uint8_t bits=x86_?32:64;std::uint64_t result=0;
    const auto d=[&](unsigned n){return static_cast<std::uint32_t>(call(n));};
    const auto text=[&](std::uint64_t pointer){return !pointer?std::u16string{}:wide?read_utf16(memory,GuestAddress{pointer},4096):ansi_to_utf16(read_ansi(memory,pointer,16384));};
    const auto read=[&](std::uint64_t pointer,unsigned size){std::vector<std::uint8_t> data(size);memory.read(GuestAddress{pointer},data);return data;};
    const auto parse=[&](std::uint64_t base,bool setting,Record& record,std::vector<std::pair<std::uint32_t,std::uint32_t>>& protocols){
        if(!base)throw Error{10014};memory.check(GuestAddress{base},x86_?60:120,Access::Read);if(memory.load(GuestAddress{base},32)!=(x86_?60:120))throw Error{10022};
        const auto value=[&](unsigned field,bool pointer=true){return memory.load(GuestAddress{base+field*unit},pointer?bits:32);};
        if(!setting && std::getenv("X64ARM_TRACE_NETWORK_ERRORS"))std::fprintf(stderr,"[namespace_query] pid=%u namespace=%u flags=%x service_class=%llx provider=%llx\n",process_id(),static_cast<std::uint32_t>(value(5,false)),d(1),static_cast<unsigned long long>(value(2)),static_cast<unsigned long long>(value(6)));
        // 指定 provider 時忽略 namespace；未指定則 NS_ALL 或本機 TCP/IP。
        if(value(6)){const auto provider=read(value(6),16);if(provider==std::vector<std::uint8_t>(nla_provider_id.begin(),nla_provider_id.end()))record.namespace_id=nla_namespace;else if(provider!=std::vector<std::uint8_t>(provider_id.begin(),provider_id.end()))throw Error{10022};}
        else if(value(5,false)==nla_namespace)record.namespace_id=nla_namespace;
        else if(value(5,false)!=0 && value(5,false)!=local_namespace)throw Error{10045};
        if(value(2)){const auto id=read(value(2),16);std::copy(id.begin(),id.end(),record.service_class.begin());if(!value(6) && value(5,false)==0 && record.service_class==nla_class_id)record.namespace_id=nla_namespace;}
        else if(!setting && record.namespace_id==nla_namespace)record.service_class=nla_class_id;
        else throw Error{10022};
        if(record.namespace_id==nla_namespace){if(setting)throw Error{10045};if(record.service_class!=nla_class_id)throw Error{10108};if(d(1)&2)throw Error{11004};}
        record.name=text(value(1));record.context=text(value(7));if(setting && record.name.empty())throw Error{10022};
        if(value(3)){record.version=std::array{static_cast<std::uint32_t>(memory.load(GuestAddress{value(3)},32)),static_cast<std::uint32_t>(memory.load(GuestAddress{value(3)+4},32))};if((*record.version)[1]>1)throw Error{10022};}
        if(setting)record.comment=text(value(4));
        if(value(14)){const auto blob=value(14);memory.check(GuestAddress{blob},2*unit,Access::Read);const auto size=memory.load(GuestAddress{blob},32),pointer=memory.load(GuestAddress{blob+unit},bits);if(size>1024*1024)throw Error{10022};if(size && !pointer)throw Error{10014};record.blob=size?read(pointer,static_cast<unsigned>(size)):std::vector<std::uint8_t>{};}
        if(setting){const auto count=value(11,false),array=value(12);if(count>256)throw Error{10022};if(count && !array)throw Error{10014};const unsigned fixed=x86_?24:40;if(count)memory.check(GuestAddress{array},static_cast<std::size_t>(count*fixed),Access::Read);
            for(std::uint64_t i=0;i<count;++i){const auto at=array+i*fixed;Address address;for(unsigned part=0;part<2;++part){const auto pointer=memory.load(GuestAddress{at+part*2*unit},bits),size=memory.load(GuestAddress{at+part*2*unit+unit},32);if(size>128 || (size && !pointer))throw Error{10014};auto data=size?read(pointer,static_cast<unsigned>(size)):std::vector<std::uint8_t>{};if(!data.empty()){if(data.size()<2)throw Error{10022};const auto family=data[0]|static_cast<unsigned>(data[1])<<8;if(family!=2 && family!=23)throw Error{10047};if(data.size()!=(family==2?16U:28U))throw Error{10022};}if(part)address.remote=std::move(data);else address.local=std::move(data);}
                address.type=static_cast<std::uint32_t>(memory.load(GuestAddress{at+4*unit},32));address.protocol=static_cast<std::uint32_t>(memory.load(GuestAddress{at+4*unit+4},32));if((address.local.empty() && address.remote.empty()) || address.type<1 || address.type>5 || address.protocol>INT32_MAX || (!address.local.empty() && !address.remote.empty() && address.local[0]!=address.remote[0]))throw Error{10022};record.addresses.push_back(std::move(address));}
        }else{const auto count=value(8,false),array=value(9);if(count>64)throw Error{10022};if(count && !array)throw Error{10014};for(std::uint64_t i=0;i<count;++i)protocols.emplace_back(static_cast<std::uint32_t>(memory.load(GuestAddress{array+8*i},32)),static_cast<std::uint32_t>(memory.load(GuestAddress{array+8*i+4},32)));if(value(10) && !text(value(10)).empty())throw Error{10045};}
    };
    if(symbol=="WSCGetApplicationCategory" || symbol=="WSCSetApplicationCategory"){
        // (Path, PathLength, Extra, ExtraLength, Get: pPermittedLspCategories｜Set: PermittedLspCategories, pPrevPermLspCat, lpErrno)：不需要 WSAStartup。
        // 路徑與引數以字元數給定（可不含 NUL），不分大小寫比對；設定需要已提升的系統管理員（否則 WSANO_RECOVERY）；未分類的應用程式類別為 0。
        const bool setting=symbol=="WSCSetApplicationCategory";const auto error_at=call(setting?6:5);std::uint32_t error=0;
        try{
            const auto path_length=d(1),extra_length=d(3);
            if(!call(0) || !path_length || path_length>32767 || extra_length>32767 || (extra_length && !call(2)))throw Error{10022};
            const auto exact=[&](std::uint64_t at,std::uint32_t length){std::u16string out;for(std::uint32_t i=0;i<length;++i)out.push_back(static_cast<char16_t>(memory.load(GuestAddress{at+std::uint64_t{i}*2},16)));while(!out.empty() && !out.back())out.pop_back();return fold(out);};
            const auto path=exact(call(0),path_length),extra=extra_length?exact(call(2),extra_length):std::u16string{};if(path.empty())throw Error{10022};
            const auto same=[&](const ApplicationCategory& item){return item.path==path && item.extra==extra;};
            if(!registry_file_.empty() && !network.external_io)throw HostCallFault("比較模式不使用持久 Winsock 目錄");
            if(setting){
                const auto categories=d(4);if(categories&~0x800000ffU)throw Error{10022};
                initialize_tokens();if(!elevated_administrator(runtime_.token_objects.at(effective_token_id())))throw Error{11003};
                Transaction transaction(runtime_.registry,registry_file_);auto items=load_categories(runtime_.registry);
                const auto found=std::find_if(items.begin(),items.end(),same);const auto previous=found==items.end()?0U:found->categories;
                if(found!=items.end())found->categories=categories;else items.push_back({path,extra,categories});
                save_categories(runtime_.registry,items);transaction.commit();if(call(5))memory.store(GuestAddress{call(5)},32,previous);
            }else{
                if(!call(4))throw Error{10022};memory.check(GuestAddress{call(4)},4,Access::Write);
                Transaction transaction(runtime_.registry,registry_file_);const auto items=load_categories(runtime_.registry);
                const auto found=std::find_if(items.begin(),items.end(),same);memory.store(GuestAddress{call(4)},32,found==items.end()?0U:found->categories);
            }
        }catch(const Error& failure){error=failure.code;}catch(const MemoryFault&){error=10014;}catch(const std::bad_alloc&){error=8;}catch(const std::length_error&){error=10055;}catch(const std::invalid_argument&){error=11003;}
        if(error){try{if(error_at)memory.store(GuestAddress{error_at},32,error);}catch(const MemoryFault&){}}
        call.return_to(state,error?UINT32_MAX:0U);return std::nullopt;
    }
    try{
        if(symbol.starts_with("GetTypeByName") || symbol.starts_with("GetNameByType")){
            if(!call(0) || !call(1))throw Error{87};
            if(!network.external_io)throw HostCallFault("比較模式不讀取宿主及持久 Winsock 服務目錄");
            std::vector<ServiceClass> classes;
            {
                RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);
                require(registry_error(transaction.error));
                classes=legacy_service_classes(runtime_.registry);
            }
            if(symbol.starts_with("GetTypeByName")){
                const auto id=service_type_by_name(classes,text(call(0)));
                if(!id)throw Error{1060};
                memory.check(GuestAddress{call(1)},id->size(),Access::Write);
                memory.write(GuestAddress{call(1)},*id);
            }else{
                WindowsGuid id{};memory.read(GuestAddress{call(0)},id);
                const auto name=service_name_by_type(classes,id);
                if(!name)throw Error{1060};
                const auto bytes=[&](){
                    if(wide)return utf16_bytes(*name);
                    auto narrow=utf16_to_ansi(*name);narrow.push_back('\0');
                    return std::vector<std::uint8_t>(narrow.begin(),narrow.end());
                }();
                if(d(2)<bytes.size())throw Error{122};
                memory.check(GuestAddress{call(1)},bytes.size(),Access::Write);
                memory.write(GuestAddress{call(1)},bytes);
            }
            call.return_to(state,0);return std::nullopt;
        }
        if(!network.startups)throw Error{10093};
        if(symbol=="WSAEnumNameSpaceProvidersA" || symbol=="WSAEnumNameSpaceProvidersW"){
            if(!call(0))throw Error{10014};const auto capacity=memory.load(GuestAddress{call(0)},32);memory.check(GuestAddress{call(0)},4,Access::Write);const auto bytes=providers(wide,x86_,call(1));
            if(!call(1) || capacity<bytes.size()){memory.store(GuestAddress{call(0)},32,bytes.size());throw Error{10014};}memory.check(GuestAddress{call(1)},bytes.size(),Access::Write);memory.write(GuestAddress{call(1)},bytes);result=2;
        }else if(symbol.starts_with("GetAddressByName")){
            // (dwNameSpace, lpServiceType, lpServiceName, lpiProtocols, dwResolution, lpServiceAsyncInfo, lpCsaddrBuffer, lpdwBufferLength,
            //  lpAliasBuffer, lpdwAliasBufferLength)：舊式名稱空間解析，回傳寫入的 CSADDR_INFO 筆數。
            // - 服務型別：SVCID_TCP／SVCID_UDP（{000900xx／000A00xx-0000-0000-C000-000000000046}，低 16 位元為連接埠），或 ServiceTypes
            //   登錄／WSAInstallServiceClass 中具 TcpPort／UdpPort 的型別；lpiProtocols（以 0 結尾）再篩選 IPPROTO_TCP／IPPROTO_UDP。
            // - RES_SERVICE：回傳服務應繫結的本機位址（INADDR_ANY＋連接埠，遠端位址同本機）；否則以宿主解析器（與 gethostbyname 相同的
            //   socket_database）解析 IPv4 位址，本機位址為 INADDR_ANY:0。lpServiceName 為空時解析本機名稱。別名以雙 NUL 結尾的字串清單輸出。
            // - 支援 NS_DEFAULT／NS_ALL（0）、NS_TCPIP_LOCAL（10）、NS_TCPIP_HOSTS（11）、NS_DNS（12）；lpServiceAsyncInfo 保留須為 NULL。
            const auto name_space=d(0),resolution=d(4);
            if(!call(1) || !call(7) || call(5) || (resolution&~0x7U))throw Error{87};
            if(name_space!=0 && name_space!=local_namespace && name_space!=11 && name_space!=12)throw Error{87};
            WindowsGuid type{};memory.read(GuestAddress{call(1)},type);
            std::vector<std::pair<std::uint32_t,std::uint16_t>> ports;
            const auto data1=std::uint32_t{type[0]}|std::uint32_t{type[1]}<<8|std::uint32_t{type[2]}<<16|std::uint32_t{type[3]}<<24;
            const auto standard=ole_standard_guid(0);
            if(std::equal(type.begin()+4,type.end(),standard.begin()+4) && ((data1>>16)==9 || (data1>>16)==0xa))
                ports.emplace_back((data1>>16)==9?6U:17U,static_cast<std::uint16_t>(data1));
            else{
                if(!registry_file_.empty() && !network.external_io)throw HostCallFault("比較模式不讀取持久 Winsock 服務目錄");
                RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);
                require(registry_error(transaction.error));
                ports=legacy_service_ports(runtime_.registry,type);
                if(ports.empty())throw Error{10108}; // WSASERVICE_NOT_FOUND
            }
            if(call(3)){
                std::vector<std::uint32_t> wanted;
                for(unsigned i=0;i<64;++i){const auto value=static_cast<std::uint32_t>(memory.load(GuestAddress{call(3)+4U*i},32));if(!value)break;wanted.push_back(value);}
                std::erase_if(ports,[&](const auto& item){return std::find(wanted.begin(),wanted.end(),item.first)==wanted.end();});
            }
            std::vector<std::array<std::uint8_t,4>> remotes;std::vector<std::string> aliases;
            if(resolution&4)remotes.push_back({});
            else if(!ports.empty()){
                if(!network.external_io)throw HostCallFault("比較模式不執行宿主名稱解析");
                socket_database::Query query;query.kind=socket_database::Kind::HostName;query.family=2;query.name=utf16_to_utf8(text(call(2)));
                const auto found=socket_database::lookup(query);
                if(found.error && found.addresses.empty())throw Error{found.error};
                for(const auto& address:found.addresses)if(address.size()==4)remotes.push_back({address[0],address[1],address[2],address[3]});
                aliases=found.aliases;
            }
            const auto count=ports.size()*remotes.size();const unsigned record=x86_?24U:40U;
            const auto needed=count*(record+32U);if(needed>0x10000000U)throw Error{8};
            memory.check(GuestAddress{call(7)},4,Access::Write);
            std::vector<std::uint8_t> alias_bytes;
            for(const auto& alias:aliases){
                if(wide){const auto bytes=utf16_bytes(utf8_to_utf16(alias));alias_bytes.insert(alias_bytes.end(),bytes.begin(),bytes.end());}
                else{const auto narrow=utf16_to_ansi(utf8_to_utf16(alias));alias_bytes.insert(alias_bytes.end(),narrow.begin(),narrow.end());alias_bytes.push_back(0);}
            }
            alias_bytes.insert(alias_bytes.end(),wide?2U:1U,std::uint8_t{0});
            const auto capacity=memory.load(GuestAddress{call(7)},32);
            if(needed && (!call(6) || capacity<needed)){memory.store(GuestAddress{call(7)},32,needed);throw Error{122};}
            if(call(8) && call(9)){
                const auto alias_capacity=memory.load(GuestAddress{call(9)},32);memory.store(GuestAddress{call(9)},32,alias_bytes.size());
                if(alias_capacity<alias_bytes.size())throw Error{122};
                memory.check(GuestAddress{call(8)},alias_bytes.size(),Access::Write);
            }else if(call(9))memory.store(GuestAddress{call(9)},32,alias_bytes.size());
            const auto base=call(6);if(x86_ && base>UINT32_MAX-needed)throw Error{10014};
            std::vector<std::uint8_t> out(needed);
            const auto put=[&](std::size_t at,std::uint64_t value,unsigned size){for(unsigned i=0;i<size;++i)out[at+i]=static_cast<std::uint8_t>(value>>(8*i));};
            std::size_t index=0;
            for(const auto& remote:remotes)for(const auto& [protocol,port]:ports){
                const auto at=index*record,local=count*record+index*32U,peer=local+16U;
                const bool service=(resolution&4)!=0;
                put(local,2,2); // sockaddr_in｛sin_family, sin_port（網路位元組序）, sin_addr｝；本機位址只在 RES_SERVICE 帶連接埠
                if(service){out[local+2]=static_cast<std::uint8_t>(port>>8);out[local+3]=static_cast<std::uint8_t>(port&0xff);}
                put(peer,2,2);out[peer+2]=static_cast<std::uint8_t>(port>>8);out[peer+3]=static_cast<std::uint8_t>(port&0xff);
                std::copy(remote.begin(),remote.end(),out.begin()+static_cast<std::ptrdiff_t>(peer+4));
                put(at,base+local,unit);put(at+unit,16,4);put(at+2U*unit,base+peer,unit);put(at+3U*unit,16,4); // SOCKET_ADDRESS｛lpSockaddr, iSockaddrLength｝×2
                put(at+4U*unit,protocol==6?1U:2U,4);put(at+4U*unit+4U,protocol,4); // iSocketType、iProtocol
                ++index;
            }
            if(!out.empty()){memory.check(GuestAddress{base},needed,Access::Write);memory.write(GuestAddress{base},out);}
            memory.store(GuestAddress{call(7)},32,needed);
            if(call(8) && call(9))memory.write(GuestAddress{call(8)},alias_bytes);
            result=count;
        }else if(symbol=="SetServiceA" || symbol=="SetServiceW" || symbol=="GetServiceA" || symbol=="GetServiceW"){
            // 舊式 RnR 服務登錄（nspapi.h），與 WSASetService／WSALookupService 共用同一份本機（NS_TCPIP_LOCAL）服務目錄與服務類別結構描述。
            // SERVICE_INFO｛lpServiceType, lpServiceName, lpComment, lpLocale, dwDisplayHint, dwVersion, dwTime, lpMachineName,
            //               LPSERVICE_ADDRESSES lpServiceAddress, BLOB ServiceSpecificInfo｝；SERVICE_ADDRESS｛dwAddressType, dwAddressFlags,
            //               dwAddressLength, dwPrincipalLength, lpAddress, lpPrincipal｝。
            const bool setting=symbol.starts_with("SetService");
            if(d(0)!=0 && d(0)!=local_namespace)throw Error{87};
            const unsigned info_size=x86_?44U:80U,address_size=x86_?24U:32U,addresses_header=x86_?4U:8U;
            const unsigned version_at=x86_?20U:36U,address_at=x86_?32U:56U,blob_at=x86_?36U:64U; // lpMachineName 在 28／48
            if(!registry_file_.empty() && !network.external_io)throw HostCallFault(setting?"比較模式不寫入持久 Winsock 服務目錄":"比較模式不讀取持久 Winsock 服務目錄");
            if(setting){
                // (dwNameSpace, dwOperation, dwFlags, lpServiceInfo, lpServiceAsyncInfo, lpdwStatusFlags)
                // SERVICE_REGISTER 1／DEREGISTER 2 對應 RNRSERVICE_REGISTER／DEREGISTER；SERVICE_FLUSH 3 無延後作業（立即寫入）；
                // SERVICE_ADD_TYPE 4／DELETE_TYPE 5 以 ServiceSpecificInfo 的 SERVICE_TYPE_INFO_ABS 安裝／移除服務類別。
                const auto operation=d(1),flags=d(2);const auto info=call(3);
                if(operation<1 || operation>5 || (flags&~0x3U) || call(4))throw Error{87};
                if(call(5)){memory.check(GuestAddress{call(5)},4,Access::Write);memory.store(GuestAddress{call(5)},32,0);}
                if(operation==3){result=0;}
                else{
                    if(!info)throw Error{87};memory.check(GuestAddress{info},info_size,Access::Read);
                    const auto type_at=memory.load(GuestAddress{info},bits);if(!type_at)throw Error{87};
                    std::array<std::uint8_t,16> type{};const auto type_bytes=read(type_at,16);std::copy(type_bytes.begin(),type_bytes.end(),type.begin());
                    const auto blob_size=static_cast<std::uint32_t>(memory.load(GuestAddress{info+blob_at},32));const auto blob=memory.load(GuestAddress{info+blob_at+unit},bits);
                    if(blob_size>1024U*1024U || (blob_size && !blob))throw Error{87};
                    Transaction transaction(runtime_.registry,registry_file_);
                    if(operation>=4){
                        auto classes=load_classes(runtime_.registry);
                        const auto existing=std::find_if(classes.begin(),classes.end(),[&](const auto& item){return item.id==type;});
                        if(operation==5){if(existing==classes.end())throw Error{1060};classes.erase(existing);}
                        else{
                            // SERVICE_TYPE_INFO_ABS｛lpTypeName, dwValueCount, SERVICE_TYPE_VALUE_ABS Values[]｝；
                            // SERVICE_TYPE_VALUE_ABS｛dwNameSpace, dwValueType, dwValueSize, lpValueName, lpValue｝。
                            if(existing!=classes.end())throw Error{1242}; // ERROR_ALREADY_REGISTERED
                            if(!blob || blob_size<2U*unit)throw Error{87};
                            ServiceClass item;item.id=type;const auto type_name=memory.load(GuestAddress{blob},bits);if(!type_name)throw Error{87};
                            item.name=text(type_name);if(item.name.empty())throw Error{87};
                            const auto count=static_cast<std::uint32_t>(memory.load(GuestAddress{blob+unit},32));const unsigned entry=x86_?20U:32U;if(count>256)throw Error{87};
                            const auto values=blob+2U*unit;
                            for(std::uint32_t i=0;i<count;++i){
                                const auto at=values+std::uint64_t{i}*entry;memory.check(GuestAddress{at},entry,Access::Read);
                                ClassInfo value;value.namespace_id=static_cast<std::uint32_t>(memory.load(GuestAddress{at},32));value.value_type=static_cast<std::uint32_t>(memory.load(GuestAddress{at+4},32));
                                const auto size=static_cast<std::uint32_t>(memory.load(GuestAddress{at+8},32));
                                const auto name_at=memory.load(GuestAddress{at+(x86_?12U:16U)},bits);const auto data_at=memory.load(GuestAddress{at+(x86_?16U:24U)},bits);
                                if(!name_at || size>65536 || (size && !data_at))throw Error{87};
                                value.name=text(name_at);if(value.name.empty())throw Error{87};if(size)value.value=read(data_at,size);
                                item.infos.push_back(std::move(value));
                            }
                            classes.push_back(std::move(item));
                        }
                        save_classes(runtime_.registry,classes);transaction.commit();
                    }else{
                        Record record;record.service_class=type;
                        const auto name_at=memory.load(GuestAddress{info+unit},bits);if(!name_at)throw Error{87};
                        record.name=text(name_at);if(record.name.empty())throw Error{87};
                        record.comment=text(memory.load(GuestAddress{info+2U*unit},bits));
                        record.version=std::array{static_cast<std::uint32_t>(memory.load(GuestAddress{info+version_at},32)),0U}; // WSAVERSION｛dwVersion, COMP_EQUAL｝
                        if(blob_size)record.blob=read(blob,blob_size);
                        // 位址的通訊端型別：標準 SVCID_TCP／SVCID_UDP 或已登錄的服務型別連接埠；都沒有時依 SERVICE_ADDRESS_FLAG_RPC_DG 判斷。
                        std::uint32_t stream_protocol=0;
                        const auto data1=std::uint32_t{type[0]}|std::uint32_t{type[1]}<<8|std::uint32_t{type[2]}<<16|std::uint32_t{type[3]}<<24;
                        const auto standard=ole_standard_guid(0);
                        if(std::equal(type.begin()+4,type.end(),standard.begin()+4) && ((data1>>16)==9 || (data1>>16)==0xa))stream_protocol=(data1>>16)==9?6U:17U;
                        else if(const auto ports=legacy_service_ports(runtime_.registry,type);!ports.empty())stream_protocol=ports.front().first;
                        if(const auto list=memory.load(GuestAddress{info+address_at},bits)){
                            const auto count=static_cast<std::uint32_t>(memory.load(GuestAddress{list},32));if(count>256)throw Error{87};
                            for(std::uint32_t i=0;i<count;++i){
                                const auto at=list+addresses_header+std::uint64_t{i}*address_size;memory.check(GuestAddress{at},address_size,Access::Read);
                                const auto address_flags=static_cast<std::uint32_t>(memory.load(GuestAddress{at+4},32));const auto length=static_cast<std::uint32_t>(memory.load(GuestAddress{at+8},32));
                                const auto pointer=memory.load(GuestAddress{at+16},bits);if(!pointer || length>128)throw Error{87};
                                Address address;address.local=read(pointer,length);
                                const auto protocol=stream_protocol?stream_protocol:(address_flags&2U)?17U:6U;address.protocol=protocol;address.type=protocol==17U?2U:1U;
                                if(!valid(address))throw Error{87};
                                record.addresses.push_back(std::move(address));
                            }
                        }
                        auto records=load(runtime_.registry);
                        const auto status=change(records,std::move(record),operation==1?0U:1U,false);
                        if(status==10108)throw Error{1060};require(status);
                        save(runtime_.registry,records);transaction.commit();
                    }
                    result=0;
                }
            }else{
                // (dwNameSpace, lpGuid, lpServiceName, dwProperties, lpBuffer, lpdwBufferSize, lpServiceAsyncInfo)：lpBuffer 收到 NS_SERVICE_INFO
                // ｛dwNameSpace, SERVICE_INFO｝陣列（x86 48、x64 88 位元組），回傳筆數；找不到服務時回 0 並設 ERROR_SERVICE_NOT_FOUND。
                // PROP_COMMENT 1、PROP_VERSION 8、PROP_ADDRESSES 0x100、PROP_ALL 0x80000000；其餘屬性（地區、顯示提示、啟動時間、電腦名稱、
                // 安全性描述元）本機目錄不保存，欄位為 0／NULL。
                if(!call(1) || !call(2) || !call(5) || call(6))throw Error{87};
                std::array<std::uint8_t,16> type{};const auto type_bytes=read(call(1),16);std::copy(type_bytes.begin(),type_bytes.end(),type.begin());
                const auto wanted=fold(text(call(2)));const auto properties=d(3);const bool all=(properties&0x80000000U)!=0;
                std::vector<Record> matches;
                {Transaction transaction(runtime_.registry,registry_file_);for(auto& record:load(runtime_.registry))if(record.registered && record.service_class==type && fold(record.name)==wanted)matches.push_back(std::move(record));}
                memory.check(GuestAddress{call(5)},4,Access::Write);
                if(matches.empty()){last_error_=1060;result=0;call.return_to(state,result);return std::nullopt;} // ERROR_SERVICE_NOT_FOUND：不是 SOCKET_ERROR
                const unsigned ns_header=x86_?4U:8U,ns_entry=info_size+ns_header; // SERVICE_INFO 含指標，依指標大小對齊
                const auto base=call(4);std::vector<std::uint8_t> out(matches.size()*ns_entry);
                const auto put=[&](std::size_t at,std::uint64_t value,unsigned size){for(unsigned i=0;i<size;++i)out[at+i]=static_cast<std::uint8_t>(value>>(8*i));};
                const auto append=[&](std::span<const std::uint8_t> data,unsigned alignment){while(out.size()%alignment)out.push_back(0);const auto at=out.size();out.insert(out.end(),data.begin(),data.end());return at;};
                const auto string=[&](std::u16string_view value){
                    if(wide)return append(utf16_bytes(value),2);
                    auto narrow=utf16_to_ansi(value);narrow.push_back('\0');return append(std::vector<std::uint8_t>(narrow.begin(),narrow.end()),1);
                };
                for(std::size_t i=0;i<matches.size();++i){
                    const auto& record=matches[i];const auto entry_at=i*ns_entry,at=entry_at+ns_header;
                    put(entry_at,record.namespace_id,4);
                    put(at,base+append(record.service_class,4),unit);put(at+unit,base+string(record.name),unit);
                    if((all || (properties&1U)) && !record.comment.empty())put(at+2U*unit,base+string(record.comment),unit);
                    if((all || (properties&8U)) && record.version)put(at+version_at,(*record.version)[0],4);
                    if((all || (properties&0x100U)) && !record.addresses.empty()){
                        const auto list=append(std::vector<std::uint8_t>(addresses_header+record.addresses.size()*address_size),unit);put(list,record.addresses.size(),4);
                        for(std::size_t n=0;n<record.addresses.size();++n){
                            const auto& address=record.addresses[n].remote.empty()?record.addresses[n].local:record.addresses[n].remote;
                            const auto bytes_at=append(address,4);const auto entry=list+addresses_header+n*address_size;
                            put(entry,static_cast<std::uint32_t>(address[0]|static_cast<unsigned>(address[1])<<8),4); // dwAddressType：位址族
                            put(entry+4,record.addresses[n].protocol==17U?2U:0U,4);put(entry+8,address.size(),4);put(entry+16,base+bytes_at,unit);
                        }
                        put(at+address_at,base+list,unit);
                    }
                    if(record.blob && !record.blob->empty()){const auto blob=append(*record.blob,unit);put(at+blob_at,record.blob->size(),4);put(at+blob_at+unit,base+blob,unit);}
                }
                const auto capacity=memory.load(GuestAddress{call(5)},32);memory.store(GuestAddress{call(5)},32,out.size());
                if(!base || capacity<out.size())throw Error{122};if(x86_ && base>UINT32_MAX-out.size())throw Error{10014};
                memory.check(GuestAddress{base},out.size(),Access::Write);memory.write(GuestAddress{base},out);
                result=matches.size();
            }
        }else if(symbol=="WSASetServiceA" || symbol=="WSASetServiceW"){
            if(d(1)>2 || (d(2)&~1U))throw Error{10022};Record request;std::vector<std::pair<std::uint32_t,std::uint32_t>> ignored;parse(call(0),true,request,ignored);
            if(!registry_file_.empty() && !network.external_io)throw HostCallFault("比較模式不寫入持久 Winsock 服務目錄");
            Transaction transaction(runtime_.registry,registry_file_);auto records=load(runtime_.registry);require(change(records,std::move(request),d(1),(d(2)&1)!=0));save(runtime_.registry,records);transaction.commit();
        }else if(symbol.starts_with("WSALookupServiceBegin")){
            if(!call(2))throw Error{10014};memory.check(GuestAddress{call(2)},unit,Access::Write);if(d(1)&~query_flags)throw Error{10022};Record query;std::vector<std::pair<std::uint32_t,std::uint32_t>> protocols;parse(call(0),false,query,protocols);
            std::vector<Record> records;
            if(query.namespace_id==nla_namespace){if(!network.external_io)throw HostCallFault("比較模式不查詢宿主網路位置");if(!snapshot_network_configuration(*network.configuration))throw Error{10091};if(!network.configuration->descriptions_loaded){iphelper::capture_interface_descriptions(*network.configuration);network.configuration->descriptions_loaded=true;}records=nla_records(*network.configuration);}
            else {if(!registry_file_.empty() && !network.external_io)throw HostCallFault("比較模式不讀取持久 Winsock 服務目錄");Transaction transaction(runtime_.registry,registry_file_);records=load(runtime_.registry);}
            Lookup lookup;lookup.flags=d(1);
            for(auto record:records){if(!record.registered || record.service_class!=query.service_class || (!query.name.empty() && fold(record.name)!=fold(query.name)) || (query.blob && record.blob!=query.blob) || (d(1)&2))continue;
                const auto context=fold(record.context),asked=fold(query.context);if(context!=asked && (!(d(1)&1) || (!asked.empty() && !context.starts_with(asked+u"/"))))continue;
                if(query.version && (!record.version || ((*query.version)[1]?(*record.version)[0]<(*query.version)[0]:(*record.version)[0]!=(*query.version)[0])))continue;
                if(!protocols.empty() && query.namespace_id!=nla_namespace){std::erase_if(record.addresses,[&](const auto& a){const auto& addr=a.remote.empty()?a.local:a.remote;const auto family=addr[0]|static_cast<unsigned>(addr[1])<<8;return std::none_of(protocols.begin(),protocols.end(),[&](const auto& p){return (!p.first || p.first==family) && (!p.second || p.second==a.protocol);});});if(record.addresses.empty())continue;}lookup.records.push_back(std::move(record));
            }if(lookup.records.empty() && query.namespace_id!=nla_namespace)throw Error{10108};if(network.namespace_lookups.size()>=1024)throw Error{8};std::sort(lookup.records.begin(),lookup.records.end(),[](const auto& a,const auto& b){return std::tie(a.context,a.name)<std::tie(b.context,b.name);});const auto handle=network.next_lookup;network.namespace_lookups.emplace(handle,std::move(lookup));++network.next_lookup;memory.store(GuestAddress{call(2)},bits,handle);
        }else if(symbol.starts_with("WSALookupServiceNext")){
            const auto found=network.namespace_lookups.find(call(0));if(found==network.namespace_lookups.end())throw Error{6};if(d(1)&~query_flags)throw Error{10022};if(!call(2))throw Error{10014};const auto capacity=memory.load(GuestAddress{call(2)},32);memory.check(GuestAddress{call(2)},4,Access::Write);auto& lookup=found->second;
            if((d(1)&0x1000) && lookup.too_small){++lookup.cursor;lookup.too_small=false;}if(lookup.cursor>=lookup.records.size())throw Error{10110};if(d(1)&2)throw Error{10110};
            const auto flags=(lookup.flags&d(1)&0xff0U)|((lookup.flags|d(1))&0x8000U);const auto bytes=information(lookup.records[lookup.cursor],wide,x86_,call(3),flags);
            if(!call(3) || capacity<bytes.size()){memory.store(GuestAddress{call(2)},32,bytes.size());lookup.too_small=true;throw Error{10014};}if(x86_ && call(3)>UINT32_MAX-bytes.size())throw Error{10014};memory.check(GuestAddress{call(3)},bytes.size(),Access::Write);memory.write(GuestAddress{call(3)},bytes);++lookup.cursor;lookup.too_small=false;
        }else if(symbol=="WSALookupServiceEnd"){if(!network.namespace_lookups.erase(call(0)))throw Error{6};}
        else if(symbol.starts_with("WSAInstallServiceClass")){
            // WSASERVICECLASSINFO：lpServiceClassId、lpszServiceClassName、dwCount、lpClassInfos；同一個類別 ID 已安裝時 WSAEALREADY。
            const auto info=call(0);if(!info)throw Error{10022};const unsigned fixed=x86_?16:32,entry=x86_?20:32;memory.check(GuestAddress{info},fixed,Access::Read);
            const auto id_at=memory.load(GuestAddress{info},bits),name_at=memory.load(GuestAddress{info+unit},bits),list=memory.load(GuestAddress{info+3*unit},bits);
            const auto count=static_cast<std::uint32_t>(memory.load(GuestAddress{info+2*unit},32));if(!id_at || !name_at || count>256 || (count && !list))throw Error{10022};
            ServiceClass item;const auto id=read(id_at,16);std::copy(id.begin(),id.end(),item.id.begin());item.name=text(name_at);if(item.name.empty())throw Error{10022};
            for(std::uint32_t i=0;i<count;++i){
                const auto at=list+std::uint64_t{i}*entry;memory.check(GuestAddress{at},entry,Access::Read);const auto info_name=memory.load(GuestAddress{at},bits);if(!info_name)throw Error{10022};
                ClassInfo value;value.name=text(info_name);if(value.name.empty())throw Error{10022};value.namespace_id=static_cast<std::uint32_t>(memory.load(GuestAddress{at+unit},32));
                value.value_type=static_cast<std::uint32_t>(memory.load(GuestAddress{at+unit+4},32));const auto size=static_cast<std::uint32_t>(memory.load(GuestAddress{at+unit+8},32));
                const auto pointer=memory.load(GuestAddress{at+(x86_?16U:24U)},bits);if(size>65536)throw Error{10022};if(size && !pointer)throw Error{10014};if(size)value.value=read(pointer,size);
                item.infos.push_back(std::move(value));
            }
            if(!registry_file_.empty() && !network.external_io)throw HostCallFault("比較模式不寫入持久 Winsock 服務目錄");
            Transaction transaction(runtime_.registry,registry_file_);auto classes=load_classes(runtime_.registry);
            if(std::any_of(classes.begin(),classes.end(),[&](const auto& other){return other.id==item.id;}))throw Error{10037};
            classes.push_back(std::move(item));save_classes(runtime_.registry,classes);transaction.commit();
        }else if(symbol=="WSARemoveServiceClass"){
            if(!call(0))throw Error{10022};std::array<std::uint8_t,16> id{};const auto bytes=read(call(0),16);std::copy(bytes.begin(),bytes.end(),id.begin());
            if(!registry_file_.empty() && !network.external_io)throw HostCallFault("比較模式不寫入持久 Winsock 服務目錄");
            Transaction transaction(runtime_.registry,registry_file_);auto classes=load_classes(runtime_.registry);
            if(!std::erase_if(classes,[&](const auto& item){return item.id==id;}))throw Error{10109};save_classes(runtime_.registry,classes);transaction.commit();
        }else if(symbol.starts_with("WSAGetServiceClassInfo") || symbol.starts_with("WSAGetServiceClassNameByClassId")){
            // ClassInfo：(lpProviderId, lpServiceClassId, lpdwBufSize, lpServiceClassInfo)，只列該 provider 名稱空間與 NS_ALL 的結構描述；
            // NameByClassId：(lpServiceClassId, lpszServiceClassName, lpdwBufferLength)，長度以位元組計（含結尾 NUL）。緩衝區不足時 WSAEFAULT 並回報所需大小。
            const bool by_id=symbol.starts_with("WSAGetServiceClassNameByClassId");const auto class_at=call(by_id?0:1),size_at=call(by_id?2:2),buffer=call(by_id?1:3);
            std::uint32_t namespace_id=0;
            if(!by_id){if(!call(0))throw Error{10022};const auto provider=read(call(0),16);
                if(std::equal(provider.begin(),provider.end(),provider_id.begin()))namespace_id=local_namespace;else if(std::equal(provider.begin(),provider.end(),nla_provider_id.begin()))namespace_id=nla_namespace;else throw Error{10022};}
            if(!class_at)throw Error{10022};if(!size_at)throw Error{10014};memory.check(GuestAddress{size_at},4,Access::Write);
            std::array<std::uint8_t,16> id{};const auto bytes=read(class_at,16);std::copy(bytes.begin(),bytes.end(),id.begin());
            if(!registry_file_.empty() && !network.external_io)throw HostCallFault("比較模式不讀取持久 Winsock 服務目錄");
            std::vector<ServiceClass> classes;{Transaction transaction(runtime_.registry,registry_file_);classes=load_classes(runtime_.registry);}
            const auto found=std::find_if(classes.begin(),classes.end(),[&](const auto& item){return item.id==id;});if(found==classes.end())throw Error{10109};
            std::vector<std::uint8_t> output;
            if(by_id){if(wide)output=utf16_bytes(found->name);else {const auto narrow=utf16_to_ansi(found->name);output.assign(narrow.begin(),narrow.end());output.push_back(0);}}
            else output=class_information(*found,wide,x86_,buffer,namespace_id);
            const auto capacity=memory.load(GuestAddress{size_at},32);memory.store(GuestAddress{size_at},32,output.size());
            if(!buffer || capacity<output.size())throw Error{10014};if(x86_ && buffer>UINT32_MAX-output.size())throw Error{10014};
            memory.check(GuestAddress{buffer},output.size(),Access::Write);memory.write(GuestAddress{buffer},output);
        }
    }catch(const Error& error){last_error_=error.code;result=UINT32_MAX;}catch(const MemoryFault&){last_error_=10014;result=UINT32_MAX;}catch(const std::bad_alloc&){last_error_=8;result=UINT32_MAX;}catch(const std::length_error&){last_error_=8;result=UINT32_MAX;}catch(const std::invalid_argument&){last_error_=10022;result=UINT32_MAX;}
    call.return_to(state,result);return std::nullopt;
}
}
