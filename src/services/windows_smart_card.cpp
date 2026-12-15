#include "x64arm/windows_services.hpp"
#include "x64arm/security_descriptor.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/windows_guid.hpp"
#include "ansi_codepage.hpp"
#include "guest_service_store.hpp"
#include "registry_text_view.hpp"
#include "service_callback_task.hpp"
#include "smart_card_state.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstring>
#include <limits>
#include <ranges>
#include <set>
#include <thread>
#if defined(__APPLE__)
#include <PCSC/winscard.h>
#include <dlfcn.h>
#endif

namespace x64arm {
std::span<const WindowsServiceDescriptor> smart_card_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        {"winscard.dll","ClassInstall32",3,0,0,1},
        {"winscard.dll","SCardEstablishContext",4,0,0,1},
        {"winscard.dll","SCardReleaseContext",1},{"winscard.dll","SCardIsValidContext",1},
        {"winscard.dll","SCardListReaderGroupsA",3},{"winscard.dll","SCardListReaderGroupsW",3},
        {"winscard.dll","SCardListReadersA",4},{"winscard.dll","SCardListReadersW",4},
        {"winscard.dll","SCardConnectA",6,0,0,0xc},{"winscard.dll","SCardConnectW",6,0,0,0xc},
        {"winscard.dll","SCardReconnect",5,0,0,0xe},{"winscard.dll","SCardDisconnect",2,0,0,2},
        {"winscard.dll","SCardStatusA",7},{"winscard.dll","SCardStatusW",7},{"winscard.dll","SCardState",5},
        {"winscard.dll","SCardGetStatusChangeA",4,0,0,0xa},{"winscard.dll","SCardGetStatusChangeW",4,0,0,0xa},
        {"winscard.dll","SCardCancel",1},{"winscard.dll","SCardFreeMemory",2},
        {"winscard.dll","SCardTransmit",7,0,0,8},{"winscard.dll","SCardControl",7,0,0,0x2a},
        {"winscard.dll","SCardGetAttrib",4,0,0,2},{"winscard.dll","SCardSetAttrib",4,0,0,0xa},
        {"winscard.dll","SCardIntroduceCardTypeA",8,0,0,0x90},{"winscard.dll","SCardIntroduceCardTypeW",8,0,0,0x90},
        {"winscard.dll","SCardForgetCardTypeA",2},{"winscard.dll","SCardForgetCardTypeW",2},
        {"winscard.dll","SCardListCardsA",6,0,0,8},{"winscard.dll","SCardListCardsW",6,0,0,8},
        {"winscard.dll","SCardListInterfacesA",4},{"winscard.dll","SCardListInterfacesW",4},
        {"winscard.dll","SCardGetProviderIdA",3},{"winscard.dll","SCardGetProviderIdW",3},
        {"winscard.dll","SCardGetCardTypeProviderNameA",5,0,0,4},{"winscard.dll","SCardGetCardTypeProviderNameW",5,0,0,4},
        {"winscard.dll","SCardSetCardTypeProviderNameA",4,0,0,4},{"winscard.dll","SCardSetCardTypeProviderNameW",4,0,0,4},
        {"winscard.dll","SCardLocateCardsA",4,0,0,8},{"winscard.dll","SCardLocateCardsW",4,0,0,8},
        {"winscard.dll","SCardLocateCardsByATRA",5,0,0,0x14},{"winscard.dll","SCardLocateCardsByATRW",5,0,0,0x14},
        {"winscard.dll","SCardIntroduceReaderA",3},{"winscard.dll","SCardIntroduceReaderW",3},
        {"winscard.dll","SCardForgetReaderA",2},{"winscard.dll","SCardForgetReaderW",2},
        {"winscard.dll","SCardIntroduceReaderGroupA",2},{"winscard.dll","SCardIntroduceReaderGroupW",2},
        {"winscard.dll","SCardForgetReaderGroupA",2},{"winscard.dll","SCardForgetReaderGroupW",2},
        {"winscard.dll","SCardAddReaderToGroupA",3},{"winscard.dll","SCardAddReaderToGroupW",3},
        {"winscard.dll","SCardRemoveReaderFromGroupA",3},{"winscard.dll","SCardRemoveReaderFromGroupW",3},
        {"winscard.dll","SCardAccessStartedEvent",0},{"winscard.dll","SCardReleaseStartedEvent",0},
        {"winscard.dll","SCardAccessNewReaderEvent",0},{"winscard.dll","SCardReleaseNewReaderEvent",1},
        {"winscard.dll","SCardReleaseAllEvents",0},
        {"winscard.dll","SCardBeginTransaction",1},{"winscard.dll","SCardEndTransaction",2,0,0,2},
        // scarddlg.dll（windows_smart_card_dialog.inc）：選卡對話框與舊式 GetOpenCardName；內部清單對話框。
        {"scarddlg.dll","SCardUIDlgSelectCardA",1},{"scarddlg.dll","SCardUIDlgSelectCardW",1},
        {"scarddlg.dll","GetOpenCardNameA",1},{"scarddlg.dll","GetOpenCardNameW",1},
    };
    return table;
}

#if defined(__APPLE__)
namespace {
constexpr std::uint32_t success=0,invalid_handle=0x80100003U,invalid_parameter=0x80100004U,
    no_memory=0x80100006U,insufficient_buffer=0x80100008U,unknown_reader=0x80100009U,
    timeout=0x8010000aU,invalid_value=0x80100011U,readers_unavailable=0x8010002eU,
    no_service=0x8010001dU,cancelled=0x80100002U,auto_allocate=UINT32_MAX;
constexpr std::uint32_t unknown_card=0x8010000dU,invalid_atr=0x80100015U,unexpected=0x8010001fU,
    unsupported_feature=0x80100022U,reader_unavailable=0x80100017U,duplicate_reader=0x8010001bU;
constexpr std::uint32_t sharing_violation=0x8010000bU,not_transacted=0x80100016U,reset_card=0x80100068U;
constexpr std::size_t guest_atr_size=36;
constexpr std::size_t buffer_limit=1024*1024;
constexpr std::string_view pnp_reader="\\\\?PnP?\\Notification";
using CardClock=std::chrono::steady_clock;
constexpr auto reader_event_poll_interval=std::chrono::milliseconds(100);
constexpr auto transaction_idle_period=std::chrono::seconds(5);

std::uint32_t win_status(std::int32_t status) {
    auto result=static_cast<std::uint32_t>(status);
    return result==SCARD_E_UNSUPPORTED_FEATURE ? 0x80100022U : result;
}
std::uint32_t native_protocol(std::uint32_t protocol) {
    return (protocol&~0x10000U)|((protocol&0x10000U)?SCARD_PROTOCOL_RAW:0U);
}
std::uint32_t win_protocol(std::uint32_t protocol) {
    constexpr std::uint32_t raw=SCARD_PROTOCOL_RAW;
    return (protocol&~raw)|((protocol&raw)?0x10000U:0U);
}
std::uint32_t win_card_state(std::uint32_t native) {
    const auto known=native&(SCARD_ABSENT|SCARD_PRESENT|SCARD_SWALLOWED|SCARD_POWERED|SCARD_NEGOTIABLE|SCARD_SPECIFIC);
    return known?static_cast<std::uint32_t>(std::bit_width(known)-1):0U;
}

// 只從固定的系統 Framework 載入 PC/SC。客體控制代碼不暴露宿主指標或控制代碼。
struct Pcsc {
    void* library=dlopen("/System/Library/Frameworks/PCSC.framework/PCSC",RTLD_LOCAL|RTLD_LAZY);
    template<class Function> Function symbol(const char* name) const {
        return library?reinterpret_cast<Function>(dlsym(library,name)):nullptr;
    }
    decltype(&::SCardEstablishContext) establish=symbol<decltype(establish)>("SCardEstablishContext");
    decltype(&::SCardReleaseContext) release=symbol<decltype(release)>("SCardReleaseContext");
    decltype(&::SCardIsValidContext) valid=symbol<decltype(valid)>("SCardIsValidContext");
    decltype(&::SCardListReaders) list=symbol<decltype(list)>("SCardListReaders");
    decltype(&::SCardConnect) connect=symbol<decltype(connect)>("SCardConnect");
    decltype(&::SCardDisconnect) disconnect=symbol<decltype(disconnect)>("SCardDisconnect");
    decltype(&::SCardReconnect) reconnect=symbol<decltype(reconnect)>("SCardReconnect");
    decltype(&::SCardBeginTransaction) begin=symbol<decltype(begin)>("SCardBeginTransaction");
    decltype(&::SCardEndTransaction) end=symbol<decltype(end)>("SCardEndTransaction");
    decltype(&::SCardGetStatusChange) change=symbol<decltype(change)>("SCardGetStatusChange");
    decltype(&::SCardStatus) status=symbol<decltype(status)>("SCardStatus");
    decltype(&::SCardCancel) cancel=symbol<decltype(cancel)>("SCardCancel");
    decltype(&::SCardGetAttrib) get_attr=symbol<decltype(get_attr)>("SCardGetAttrib");
    decltype(&::SCardSetAttrib) set_attr=symbol<decltype(set_attr)>("SCardSetAttrib");
    decltype(&::SCardTransmit) transmit=symbol<decltype(transmit)>("SCardTransmit");
    decltype(&::SCardControl132) control=symbol<decltype(control)>("SCardControl132");
    bool available() const {
        return establish && release && valid && list && connect && disconnect && reconnect && change && status &&
            cancel && get_attr && set_attr && transmit && control;
    }
};
const Pcsc& pcsc() {
    static const Pcsc transport;
    return transport;
}
struct CardContext {
    SCARDCONTEXT native{};
    std::uint32_t scope{};
    bool open{};
    std::uint64_t cancellation{};
    std::set<std::uint64_t> allocations;
    std::vector<std::string> readers;
    std::vector<std::pair<std::string,std::string>> visible_readers;
    std::uint16_t reader_generation{};
    ~CardContext(){if(open)(void)pcsc().release(native);}
};
std::uint32_t establish_card_context(std::unique_ptr<CardContext>& result,std::uint32_t scope){
    auto context=std::make_unique<CardContext>();
    const auto error=win_status(pcsc().establish(scope,nullptr,nullptr,&context->native));
    if(error)return error;
    context->open=true;
    context->scope=scope;
    result=std::move(context);
    return success;
}
struct NativeCard {
    CardContext channel;
    SCARDHANDLE native{};
    std::uint32_t share{},protocols{};
    bool connected{};
    ~NativeCard(){if(connected)(void)pcsc().disconnect(native,SCARD_LEAVE_CARD);}
    std::uint32_t end_transaction(std::uint32_t disposition)const{
        const auto status=win_status(pcsc().end(native,disposition));
        if(status==reset_card){
            // 舊版宿主在回報重設時仍可能持有鎖。恢復宿主協定再放鎖，客體仍收到重設警告。
            std::uint32_t active=0;
            if(!win_status(pcsc().reconnect(native,share,protocols,SCARD_LEAVE_CARD,&active)))
                (void)pcsc().end(native,SCARD_LEAVE_CARD);
        }
        return status;
    }
};
std::shared_ptr<NativeCard> allocate_native_card(){
    return {new NativeCard,[](NativeCard* connection){
        if(connection->connected){
            // 中止或關閉 context 時，最後一個引用可能在客體續行釋放；宿主 disconnect 仍可能等待其他交易。
            try{std::thread([connection]{delete connection;}).detach();return;}
            catch(const std::system_error&){}
        }
        delete connection;
    }};
}
struct CardError {std::uint32_t code;};
void require_card(bool condition,std::uint32_t code=invalid_parameter){if(!condition)throw CardError{code};}

struct CardWork {
    enum class Kind { Begin, End, Disconnect, Expire };
    static constexpr std::uint32_t pending=UINT32_MAX;
    std::shared_ptr<NativeCard> connection;
    Kind kind;
    std::atomic<std::uint32_t> result{pending};
    std::atomic<bool> stop{};
    bool claimed{};
    CardWork(std::shared_ptr<NativeCard> source,Kind action):connection(std::move(source)),kind(action){}
    ~CardWork(){
        if(kind==Kind::Begin && result.load(std::memory_order_acquire)==success && !claimed)
            (void)connection->end_transaction(SCARD_LEAVE_CARD);
    }
};
struct Card {
    std::shared_ptr<CardContext> context;
    std::shared_ptr<NativeCard> connection=allocate_native_card();
    std::weak_ptr<CardWork> work;
    std::shared_ptr<CardWork> expiry;
    std::string reader_name,device_name;
    CardClock::time_point transaction_deadline{};
    bool reset_required{};
};
std::shared_ptr<CardWork> queue_card_work(const std::shared_ptr<NativeCard>& card,CardWork::Kind kind,std::uint32_t disposition){
    auto work=std::make_shared<CardWork>(card,kind);
    static std::atomic<unsigned> running{};
    if(running.fetch_add(1,std::memory_order_relaxed)>=64){
        running.fetch_sub(1,std::memory_order_relaxed);
        throw CardError{no_memory};
    }
    try{
        std::thread([work,disposition]{
            auto& native=*work->connection;
            std::uint32_t result;
            if(work->kind==CardWork::Kind::Begin){
                for(;;){
                    if(work->stop.load(std::memory_order_acquire) || work.use_count()==1){result=cancelled;break;}
                    result=win_status(pcsc().begin(native.native));
                    if(result!=sharing_violation)break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
            }
            else if(work->kind==CardWork::Kind::Disconnect){
                result=win_status(pcsc().disconnect(native.native,disposition));
                if(!result || result==invalid_handle)native.connected=false;
            }else result=native.end_transaction(disposition);
            work->result.store(result,std::memory_order_release);
            running.fetch_sub(1,std::memory_order_relaxed);
        }).detach();
    }catch(const std::system_error&){
        running.fetch_sub(1,std::memory_order_relaxed);
        throw CardError{no_memory};
    }
    return work;
}

constexpr std::u16string_view calais_path=u"\\Software\\Microsoft\\Cryptography\\Calais";
constexpr std::u16string_view all_readers=u"scard$allreaders",default_readers=u"scard$defaultreaders",
    local_readers=u"scard$localreaders",system_readers=u"scard$systemreaders";
constexpr std::u16string_view primary_provider=u"Primary Provider",card_interfaces=u"Interfaces";
std::u16string_view provider_field(std::uint32_t id){
    switch(id){
        case 1:return primary_provider;
        case 2:return u"Crypto Provider";
        case 3:return u"Smart Card Key Storage Provider";
        case 0x80000001U:return u"80000001";
        default:throw CardError{invalid_parameter};
    }
}
std::uint32_t card_registry_status(std::uint32_t error){
    switch(error){
        case 0:return success;
        case 2:return unknown_card;
        case 5:return 0x80100027U; // SCARD_E_NO_ACCESS
        case 8:return no_memory;
        default:return unexpected;
    }
}
std::span<const std::uint8_t> card_binary(const std::map<std::u16string,RegistryValue>& values,std::u16string_view name){
    const auto item=values.find(registry_text_fold(std::u16string(name)));
    if(item==values.end() || item->second.type!=3)return {};
    return item->second.bytes;
}
struct CardAtr {
    std::vector<std::uint8_t> bytes,mask;
    bool matches(std::span<const std::uint8_t> candidate) const {
        if(bytes.empty() || candidate.size()<bytes.size())return false;
        for(std::size_t i=0;i<bytes.size();++i){
            const auto bits=mask.empty()?0xffU:mask[i];
            if((candidate[i]&bits)!=(bytes[i]&bits))return false;
        }
        return true;
    }
};

using RegistryFields=std::vector<std::pair<std::u16string,std::optional<RegistryValue>>>;
std::u16string reader_group_path(std::u16string root,std::u16string_view group){
    root+=u"\\reader groups\\";
    for(const auto c:group){
        if(c==u'%')root+=u"%25";
        else if(c==u'\\')root+=u"%5c";
        else root+=c;
    }
    return root;
}
std::vector<std::pair<std::u16string,std::u16string>> registry_levels(
        const RegistryState& registry,const std::u16string& path,const std::u16string& display){
    std::vector<std::pair<std::u16string,std::u16string>> levels;
    for(std::size_t pos=2;pos<path.size();){
        const auto end=path.find(u'\\',pos),stop=end==path.npos?path.size():end;
        const auto level=path.substr(0,stop);
        if(!registry.keys.contains(level))levels.emplace_back(level,display.substr(pos,stop-pos));
        if(end==path.npos)break;
        pos=end+1;
    }
    return levels;
}
RegistryValue reader_flag(bool enabled){return {4,{static_cast<std::uint8_t>(enabled),0,0,0}};}
std::optional<bool> reader_flag(const RegistryValue& value){
    if(value.type!=4 || value.bytes.size()!=4)return {};
    return std::ranges::any_of(value.bytes,[](std::uint8_t byte){return byte!=0;});
}
struct ReaderEntry {
    std::string display,device;
};
struct ReaderGroup {
    std::u16string display;
    std::map<std::u16string,bool,std::less<>> members;
    bool contains(std::u16string_view name,bool default_group=false)const{
        const auto entry=members.find(name);
        return entry==members.end()?default_group:entry->second;
    }
    bool populated()const{return std::ranges::any_of(members,[](const auto& item){return item.second;});}
};
struct ReaderDirectory {
    std::map<std::u16string,ReaderEntry,std::less<>> known,connected;
    std::map<std::u16string,ReaderGroup,std::less<>> groups;
    const ReaderEntry* find(std::string_view name,bool wide,bool attached=true)const{
        const auto& entries=attached?connected:known;
        const auto key=registry_text_fold(utf8_to_utf16_lossy(name));
        if(const auto direct=entries.find(key);direct!=entries.end())return &direct->second;
        if(wide)return nullptr;
        // ANSI 的有損顯示名稱若對應多部讀卡機，避免任選其中一部。
        const ReaderEntry* match=nullptr;
        for(const auto& [_,reader]:entries)if(ansi_to_utf8(utf8_to_ansi(reader.display))==name){
            if(match)return nullptr;
            match=&reader;
        }
        return match;
    }
    bool included(std::u16string_view group,std::u16string_view reader)const{
        if(group==all_readers || group==local_readers || group==system_readers)return true;
        const auto definition=groups.find(group);
        return definition==groups.end()?group==default_readers:definition->second.contains(reader,group==default_readers);
    }
};

template<class Readable>
ReaderDirectory read_directory(const RegistryState& registry,std::span<const std::u16string> roots,
        std::span<const std::string> physical,bool with_groups,const Readable& readable){
    ReaderDirectory output;
    std::map<std::u16string,std::string> devices;
    for(const auto& name:physical){
        auto key=registry_text_fold(utf8_to_utf16_lossy(name));
        devices.try_emplace(key,name);
        output.known.try_emplace(std::move(key),ReaderEntry{name,name});
    }
    const RegistryTextView view{registry,{},std::nullopt,false};
    for(const auto& root:roots|std::views::reverse){
        const auto path=root+u"\\readers";
        if(const auto rows=registry.keys.find(path);rows!=registry.keys.end() && readable(path)){
            for(const auto& [key,value]:rows->second){
                if(key.empty())continue;
                if(reader_flag(value).value_or(false)){output.known.erase(key);continue;}
                const auto display=value.display_name.empty()?key:value.display_name;
                if(auto device=view.value_at(path,key);device && !device->empty())
                    output.known[key]={utf16_to_utf8(display),utf16_to_utf8(*device)};
            }
        }
        if(!with_groups)continue;
        const auto prefix=root+u"\\reader groups\\";
        for(auto group=registry.keys.lower_bound(prefix);group!=registry.keys.end() && group->first.starts_with(prefix);++group){
            const auto leaf=group->first.substr(prefix.size());
            if(leaf.find(u'\\')!=leaf.npos || !readable(group->first))continue;
            const auto named=registry.display_names.find(group->first);
            const auto display=named==registry.display_names.end()?leaf:named->second;
            const auto key=registry_text_fold(display);
            auto& entry=output.groups[key];
            entry.display=display;
            if(const auto marker=group->second.find(u"");marker!=group->second.end() && reader_flag(marker->second).value_or(false))
                entry.members.clear();
            for(const auto& [reader,value]:group->second)
                if(const auto flag=reader_flag(value);!reader.empty() && flag)entry.members[reader]=*flag;
        }
    }
    for(const auto& [key,reader]:output.known){
        const auto live=devices.find(registry_text_fold(utf8_to_utf16_lossy(reader.device)));
        if(live!=devices.end())output.connected.emplace(key,ReaderEntry{reader.display,live->second});
    }
    return output;
}
CardAtr registered_atr(const std::map<std::u16string,RegistryValue>& values){
    const auto bytes=card_binary(values,u"atr"),mask=card_binary(values,u"atrmask");
    if(bytes.size()>guest_atr_size || (!mask.empty() && mask.size()!=bytes.size()))return {};
    return {{bytes.begin(),bytes.end()},{mask.begin(),mask.end()}};
}
// SCardListCards 的 ATR 沒有另外傳長度，依 T0／TD 的介面欄位及歷史欄位計算。
std::size_t guest_atr_length(GuestMemory& memory,std::uint64_t address){
    const auto byte=[&](std::size_t offset){return static_cast<unsigned>(memory.load(GuestAddress{address+offset},8));};
    const auto convention=byte(0),format=byte(1);
    require_card(convention==0x3b || convention==0x3f,invalid_atr);
    unsigned fields=format;
    std::size_t end=2;
    bool checksum=false;
    for(;;){
        end+=static_cast<std::size_t>(std::popcount(fields&0x70U));
        if(!(fields&0x80U))break;
        require_card(end<guest_atr_size,invalid_atr);
        fields=byte(end++);
        checksum=checksum || (fields&0xfU)!=0;
    }
    end+=(format&0xfU)+static_cast<unsigned>(checksum);
    require_card(end<=guest_atr_size,invalid_atr);
    return end;
}

std::vector<std::string> native_strings(std::span<const char> data) {
    std::vector<std::string> result;
    // 讀取範圍以 PC/SC 實際回報的長度為界，接受 macOS 無讀卡機時的單一 NUL。
    while(!data.empty() && data.front()) {
        const auto end=std::ranges::find(data,'\0');
        require_card(end!=data.end(),invalid_value);
        result.emplace_back(data.begin(),end);
        data=data.subspan(static_cast<std::size_t>(end-data.begin())+1);
    }
    return result;
}
std::uint32_t snapshot_readers(CardContext& context) {
    std::uint32_t size=0;
    auto error=win_status(pcsc().list(context.native,nullptr,nullptr,&size));
    if(error && error!=readers_unavailable)return error;
    std::vector<std::string> names;
    if(!error && size>1){
        for(unsigned attempt=0;attempt<3;++attempt){
            require_card(size<=buffer_limit,invalid_value);
            std::vector<char> data(size);
            error=win_status(pcsc().list(context.native,nullptr,data.data(),&size));
            if(error==readers_unavailable)break;
            if(error==insufficient_buffer)continue;
            if(error)return error;
            require_card(size<=data.size(),invalid_value);
            names=native_strings(std::span(data).first(size));
            break;
        }
        if(error && error!=readers_unavailable)return error;
    }
    context.readers=std::move(names);
    return success;
}
std::vector<std::uint8_t> guest_strings(std::span<const std::string> strings,bool wide) {
    std::vector<std::uint8_t> bytes;
    for(const auto& string:strings){
        auto text=utf8_to_utf16_lossy(string);
        if(wide){
            const auto value=utf16_bytes(text);
            bytes.insert(bytes.end(),value.begin(),value.end());
        }else{
            const auto value=utf16_to_ansi(text);
            bytes.insert(bytes.end(),value.begin(),value.end());
            bytes.push_back(0);
        }
    }
    if(strings.empty())bytes.resize(wide?2:1);
    bytes.resize(bytes.size()+(wide?2:1));
    return bytes;
}
struct ReaderWatch {
    std::string name;
    std::uint32_t current{},events{};
    std::vector<std::uint8_t> atr;
};
void write_watches(GuestMemory& memory,std::uint64_t address,unsigned unit,std::span<const ReaderWatch> watches){
    const auto stride=2*unit+12+guest_atr_size;
    memory.check(GuestAddress{address},watches.size()*stride,Access::Write);
    for(std::size_t i=0;i<watches.size();++i){
        const auto out=address+i*stride+2*unit+4;
        const auto& watch=watches[i];
        if(watch.current&SCARD_STATE_IGNORE)continue;
        memory.store(GuestAddress{out},32,watch.events);
        memory.store(GuestAddress{out+4},32,watch.atr.size());
        memory.fill(GuestAddress{out+8},0,guest_atr_size);
        if(!watch.atr.empty())memory.write(GuestAddress{out+8},watch.atr);
    }
}
std::uint32_t poll_readers(CardContext& context,const ReaderDirectory& directory,std::span<ReaderWatch> watches,bool wide) {
    std::vector<SCARD_READERSTATE_A> rows;
    std::vector<ReaderWatch*> bound;
    bool changed=false;
    for(auto& watch:watches){
        watch.atr.clear();
        if(watch.current&SCARD_STATE_IGNORE){
            watch.events=SCARD_STATE_IGNORE;
            continue;
        }
        if(watch.name==pnp_reader){
            watch.events=std::uint32_t{context.reader_generation}<<16;
            if((watch.current>>16)!=context.reader_generation){
                watch.events|=SCARD_STATE_CHANGED;
                changed=true;
            }
            continue;
        }
        const auto* reader=directory.find(watch.name,wide);
        if(!reader){
            watch.events=SCARD_STATE_UNAVAILABLE;
            if(!directory.find(watch.name,wide,false))watch.events|=SCARD_STATE_UNKNOWN;
            if((watch.current&(SCARD_STATE_UNKNOWN|SCARD_STATE_UNAVAILABLE))!=watch.events){
                watch.events|=SCARD_STATE_CHANGED;
                changed=true;
            }
            continue;
        }
        SCARD_READERSTATE_A row{};
        row.szReader=reader->device.c_str();
        row.dwCurrentState=watch.current&~std::uint32_t{SCARD_STATE_CHANGED};
        rows.push_back(row);
        bound.push_back(&watch);
    }
    if(!rows.empty()){
        const auto error=win_status(pcsc().change(context.native,0,rows.data(),static_cast<std::uint32_t>(rows.size())));
        // 讀卡機可能在列舉與查詢之間拔除；下一次輪詢會用新快照重建連結。
        if(error==unknown_reader || error==readers_unavailable)return timeout;
        if(error && error!=timeout)return error;
        for(std::size_t i=0;i<rows.size();++i){
            const auto& row=rows[i];
            auto& watch=*bound[i];
            watch.events=row.dwEventState;
            const auto length=std::min<std::size_t>(row.cbAtr,sizeof(row.rgbAtr));
            watch.atr.assign(row.rgbAtr,row.rgbAtr+length);
            changed=changed || (row.dwEventState&SCARD_STATE_CHANGED);
        }
    }
    return changed?success:timeout;
}
}

struct SmartCardState {
    std::map<std::uint64_t,std::shared_ptr<CardContext>> contexts;
    std::set<std::uint64_t> allocations;
    // 先關閉卡片，再釋放建立卡片的 context。
    std::map<std::uint64_t,std::shared_ptr<Card>> cards;
    std::set<std::uint64_t> transactions;
    std::unique_ptr<CardContext> event_context;
    std::set<std::uint64_t> reader_events;
    std::uint64_t started_event{};
    std::uint32_t started_references{};
    bool reader_baseline{},manager_started{};
    CardClock::time_point next_event_poll{};
};
#endif

std::uint32_t WindowsServices::start_smart_card_resource_manager(){
#if defined(__APPLE__)
    if(!runtime_.network.external_io || !pcsc().available())return 1062; // ERROR_SERVICE_NOT_ACTIVE
    auto& registry=runtime_.registry;
    const auto service_path=guest_service::path(u"SCardSvr");
    const auto disabled=[&]{
        const auto service=registry.keys.find(service_path);
        return service!=registry.keys.end() && guest_service::number(service->second,u"start",3)==4;
    };
    try{
        {
            RegistryTransaction transaction(registry,registry_file_,&registry_store_cache_,true);
            if(transaction.error)return transaction.error;
            if(disabled())return 1058; // ERROR_SERVICE_DISABLED
        }
        auto& state=process_smart_cards(processes_);
        if(!state)state=std::make_shared<SmartCardState>();
        std::unique_ptr<CardContext> prepared;
        if(!state->event_context || win_status(pcsc().valid(state->event_context->native))){
            const auto error=establish_card_context(prepared,SCARD_SCOPE_SYSTEM);
            if(error)return error==no_memory?8U:1062U;
        }
        auto display=std::u16string(1,2)+std::u16string(calais_path)+u"\\Readers";
        const auto path=registry_text_fold(display);
        const auto configured=transaction_registry_edit([&](bool& changed)->std::uint32_t{
            if(disabled())return 1058;
            const auto levels=registry_levels(registry,path,display);
            if(levels.empty())return 0;
            if(registry.keys.size()+levels.size()>4096)return 8;
            const auto error=edit_registry_values(path,levels,{},false,runtime_.system_filetime());
            changed=!error;
            return error;
        });
        if(configured)return configured;
        if(prepared){
            state->event_context=std::move(prepared);
            state->reader_baseline=false;
        }
        // 安裝器持有資源管理員的連線；事件引用歸零只釋放事件，服務仍可使用。
        state->manager_started=true;
        state->next_event_poll={};
        poll_smart_card_events();
        return 0;
    }catch(const SecurityDescriptorError& error){return error.code;}
    catch(const std::bad_alloc&){return 8;}
#else
    return 1062;
#endif
}

std::uint64_t WindowsServices::smart_card_wakeup_ns()const{
#if defined(__APPLE__)
    const auto* cards=process_smart_cards(processes_);
    if(!cards)return 0;
    auto next=CardClock::time_point::max();
    if(cards->started_event || !cards->reader_events.empty())next=cards->next_event_poll;
    const auto now=CardClock::now();
    for(const auto handle:cards->transactions){
        const auto& card=*cards->cards.at(handle);
        const auto expiry=card.work.expired() && !card.expiry?card.transaction_deadline:
            std::max(card.transaction_deadline,now+std::chrono::milliseconds(10));
        next=std::min(next,expiry);
    }
    if(next==CardClock::time_point::max())return 0;
    const auto remaining=std::chrono::nanoseconds(next-now).count();
    return static_cast<std::uint64_t>(std::max<std::int64_t>(1,remaining));
#else
    return 0;
#endif
}

void WindowsServices::poll_smart_card_events(){
#if defined(__APPLE__)
    if(!processes_)return;
    auto& cards=process_smart_cards(processes_);
    if(!cards)return;
    const auto now=CardClock::now();
    std::erase_if(cards->transactions,[&](const auto handle){
        auto& card=*cards->cards.at(handle);
        if(card.expiry){
            if(card.expiry->result.load(std::memory_order_acquire)==CardWork::pending)return false;
            card.expiry.reset();
            return true;
        }
        if(now<card.transaction_deadline || !card.work.expired())return false;
        try{
            card.expiry=queue_card_work(card.connection,CardWork::Kind::Expire,SCARD_RESET_CARD);
            card.reset_required=true;
        }catch(const CardError&){card.transaction_deadline=now+reader_event_poll_interval;}
        catch(const std::bad_alloc&){card.transaction_deadline=now+reader_event_poll_interval;}
        return false;
    });
    if(!cards->started_event && cards->reader_events.empty())return;
    if(now<cards->next_event_poll)return;
    cards->next_event_poll=now+reader_event_poll_interval;
    if(cards->started_event && !runtime_.wait_objects.contains(cards->started_event)){
        cards->started_event=0;
        cards->started_references=0;
    }
    std::erase_if(cards->reader_events,[&](auto handle){return !runtime_.wait_objects.contains(handle);});
    if(cards->reader_events.empty())cards->reader_baseline=false;
    if(!cards->started_event && cards->reader_events.empty()){
        if(!cards->manager_started)cards->event_context.reset();
        return;
    }
    bool ready=false;
    try{
        if(!cards->event_context)(void)establish_card_context(cards->event_context,cards->manager_started?SCARD_SCOPE_SYSTEM:SCARD_SCOPE_USER);
        if(cards->event_context){
            auto& context=*cards->event_context;
            ready=!win_status(pcsc().valid(context.native));
            if(ready && !cards->reader_events.empty()){
                const auto previous=context.readers;
                ready=!snapshot_readers(context);
                if(ready){
                    if(cards->reader_baseline && std::ranges::any_of(context.readers,[&](const auto& reader){
                        return std::ranges::find(previous,reader)==previous.end();
                    }))for(const auto handle:cards->reader_events)runtime_.wait_objects.at(handle).set_signal(true);
                    cards->reader_baseline=true;
                }
            }
        }
    }catch(const CardError&){}
    catch(const std::bad_alloc&){}
    if(!ready){cards->event_context.reset();cards->reader_baseline=false;}
    if(cards->started_event)runtime_.wait_objects.at(cards->started_event).set_signal(ready);
#endif
}

std::optional<std::uint32_t> WindowsServices::invoke_smart_card(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(service.symbol=="ClassInstall32")return invoke_smart_card_class_installer(state,memory,service);
    const WindowsCall arg(state,memory,service);
    const auto finish=[&](std::uint64_t result){arg.return_to(state,result);return std::optional<std::uint32_t>{};};
#if !defined(__APPLE__)
    if(service.symbol.starts_with("SCardAccess") && service.symbol.ends_with("Event")){last_error_=1062;return finish(0);}
    if(service.symbol=="SCardReleaseStartedEvent" || service.symbol=="SCardReleaseAllEvents")return finish(0);
    return finish(0x8010001dU); // 沒有接上的 PC/SC 資源管理員（scarddlg 亦同）。
#else
#include "windows_smart_card_dialog.inc"
    const auto name=service.symbol;
    const auto operation=name.ends_with('A') || name.ends_with('W')?name.substr(0,name.size()-1):name;
    const bool card_work=name=="SCardBeginTransaction" || name=="SCardEndTransaction" || name=="SCardDisconnect";
    if(card_work || operation=="SCardGetStatusChange"){
        const auto kind=card_work?name:operation;
        if(service_callback::completed(this,threads_.current,kind,state))return nested_continuation(state,memory,kind,{});
    }
    const bool catalog=operation=="SCardListCards" || operation=="SCardListInterfaces" ||
        operation=="SCardIntroduceCardType" || operation=="SCardForgetCardType" ||
        operation=="SCardGetProviderId" || operation=="SCardGetCardTypeProviderName" ||
        operation=="SCardSetCardTypeProviderName";
    const bool list_readers=operation=="SCardListReaders" || operation=="SCardListReaderGroups";
    const bool introduce_group=operation=="SCardIntroduceReaderGroup";
    const bool manage_readers=introduce_group || operation=="SCardForgetReaderGroup" ||
        operation=="SCardIntroduceReader" || operation=="SCardForgetReader" ||
        operation=="SCardAddReaderToGroup" || operation=="SCardRemoveReaderFromGroup";
    const bool access_event=name=="SCardAccessStartedEvent" || name=="SCardAccessNewReaderEvent";
    const bool release_event=name=="SCardReleaseStartedEvent" || name=="SCardReleaseNewReaderEvent" || name=="SCardReleaseAllEvents";
    if(access_event && (!runtime_.network.external_io || !pcsc().available())){last_error_=1062;return finish(0);}
    const bool offline_free=name=="SCardFreeMemory" && !arg(0);
    if(!catalog && !offline_free && !release_event && (!runtime_.network.external_io || !pcsc().available()))return finish(no_service);
    const bool wide=name.ends_with('W');
    const unsigned unit=x86_?4U:8U;
    const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto word=[&](std::uint64_t p){return static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));};
    const auto put=[&](std::uint64_t p,std::uint32_t value){memory.store(GuestAddress{p},32,value);};
    const auto put_pointer=[&](std::uint64_t p,std::uint64_t value){memory.store(GuestAddress{p},bits,value);};
    const auto d=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
    const auto text=[&](std::uint64_t p){
        require_card(p!=0);
        return wide?utf16_to_utf8(read_utf16(memory,GuestAddress{p},4096)):ansi_to_utf8(read_ansi(memory,p,4096));
    };
    auto& owner=process_smart_cards(processes_);
    try {
        if(access_event || release_event){
            if(!owner && release_event)return finish(name=="SCardReleaseNewReaderEvent"?invalid_handle:success);
            if(!owner)owner=std::make_shared<SmartCardState>();
            const auto erase_event=[&](std::uint64_t handle){
                runtime_.wait_objects.erase(handle);
                runtime_.handle_flags.erase(handle);
            };
            if(release_event){
                if(name=="SCardReleaseNewReaderEvent"){
                    if(!owner->reader_events.erase(arg(0)))return finish(invalid_handle);
                    erase_event(arg(0));
                }else if(name=="SCardReleaseAllEvents"){
                    for(const auto handle:owner->reader_events)erase_event(handle);
                    owner->reader_events.clear();
                    if(owner->started_event)erase_event(owner->started_event);
                    owner->started_event=0;
                    owner->started_references=0;
                }else if(owner->started_references && !--owner->started_references){
                    erase_event(owner->started_event);
                    owner->started_event=0;
                }
                if(owner->reader_events.empty())owner->reader_baseline=false;
                if(!owner->started_event && owner->reader_events.empty() && !owner->manager_started)owner->event_context.reset();
                return finish(success);
            }
            const bool started=name=="SCardAccessStartedEvent";
            if(started && owner->started_event && runtime_.wait_objects.contains(owner->started_event)){
                require_card(owner->started_references<UINT32_MAX,no_memory);
                ++owner->started_references;
                return finish(owner->started_event);
            }
            require_card(runtime_.wait_objects.size()<process_handle_limit && owner->reader_events.size()<1024,no_memory);
            const auto handle=runtime_.allocate_wait_handle();
            WaitObject event;
            event.kind=WaitObject::Kind::Event;
            event.manual_reset=started;
            event.access=0x100000U;
            if(!started)owner->reader_events.insert(handle);
            try{runtime_.wait_objects.emplace(handle,std::move(event));}
            catch(...){owner->reader_events.erase(handle);throw;}
            if(started){owner->started_event=handle;owner->started_references=1;}
            owner->next_event_poll={};
            poll_smart_card_events();
            return finish(handle);
        }
        if(name=="SCardEstablishContext"){
            require_card(!arg(1) && !arg(2) && arg(3));
            put_pointer(arg(3),0);
            require_card(d(0)==SCARD_SCOPE_USER || d(0)==SCARD_SCOPE_TERMINAL || d(0)==SCARD_SCOPE_SYSTEM,invalid_value);
            if(!owner)owner=std::make_shared<SmartCardState>();
            require_card(owner->contexts.size()<1024,no_memory);
            auto context=std::make_shared<CardContext>();
            context->scope=d(0);
            // 每個客體 context 都獨立；host scope 沿用目前的宿主程序使用者。
            const auto error=win_status(pcsc().establish(d(0),nullptr,nullptr,&context->native));
            if(error)return finish(error);
            context->open=true;
            const auto handle=runtime_.allocate_wait_handle();
            owner->contexts.emplace(handle,context);
            try{put_pointer(arg(3),handle);}
            catch(...){owner->contexts.erase(handle);throw;}
            return finish(success);
        }
        if(!owner && (catalog || list_readers || introduce_group) && !arg(0))owner=std::make_shared<SmartCardState>();
        require_card(bool(owner),invalid_handle);
        const auto context_entry=owner->contexts.find(arg(0));
        const auto card_entry=owner->cards.find(arg(0));
        auto context=context_entry==owner->contexts.end()?nullptr:context_entry->second;
        auto card=card_entry==owner->cards.end()?nullptr:card_entry->second;
        const auto require_context=[&]{require_card(bool(context),invalid_handle);};
        const auto require_card_handle=[&]{
            require_card(card && card->context->open,invalid_handle);
            context=card->context;
            if(card->expiry && card->expiry->result.load(std::memory_order_acquire)!=CardWork::pending){
                card->expiry.reset();
                owner->transactions.erase(arg(0));
            }
            const bool recover=name=="SCardReconnect" || name=="SCardDisconnect";
            if(!recover)require_card(!card->reset_required,reset_card);
            require_card(card->work.expired() && !card->expiry,sharing_violation);
            if(owner->transactions.contains(arg(0)))card->transaction_deadline=CardClock::now()+transaction_idle_period;
        };
        const auto allocations=[&]() -> auto& {return context?context->allocations:owner->allocations;};
        struct Output {
            std::uint64_t address,count;
            unsigned character_bytes;
            std::span<const std::uint8_t> data;
        };
        // 先核對所有需求長度，再分配 SCARD_AUTOALLOCATE。任一輸出不足時不交付一半的配置。
        const auto publish=[&](std::initializer_list<Output> outputs,bool update_on_short=true){
            std::array<std::uint32_t,2> capacity{};
            std::array<std::uint64_t,2> allocated{};
            bool short_buffer=false;
            std::size_t i=0;
            for(const auto& item:outputs){
                if(item.count){
                    memory.check(GuestAddress{item.count},4,Access::Write);
                    capacity[i]=word(item.count);
                    if(item.address){
                        if(capacity[i]==auto_allocate)memory.check(GuestAddress{item.address},unit,Access::Write);
                        else if(capacity[i]<item.data.size()/item.character_bytes)short_buffer=true;
                        else if(!item.data.empty())memory.check(GuestAddress{item.address},item.data.size(),Access::Write);
                    }
                }else require_card(!item.address);
                ++i;
            }
            if(short_buffer && !update_on_short)return insufficient_buffer;
            for(const auto& item:outputs)
                if(item.count)put(item.count,static_cast<std::uint32_t>(item.data.size()/item.character_bytes));
            if(short_buffer)return insufficient_buffer;
            try{
                i=0;
                for(const auto& item:outputs) {
                    if(item.address && capacity[i]==auto_allocate) {
                        require_card(allocations().size()<4096,no_memory);
                        allocated[i]=allocate_heap(memory,std::max<std::size_t>(item.data.size(),1));
                        require_card(allocated[i]!=0,no_memory);
                        allocations().insert(allocated[i]);
                    }
                    ++i;
                }
                i=0;
                for(const auto& item:outputs){
                    if(item.address){
                        if(!item.data.empty())memory.write(GuestAddress{allocated[i]?allocated[i]:item.address},item.data);
                        if(allocated[i])put_pointer(item.address,allocated[i]);
                    }
                    ++i;
                }
            }catch(...){
                for(const auto address:allocated)if(address){
                    allocations().erase(address);
                    (void)free_heap(memory,address,state);
                }
                throw;
            }
            return success;
        };
        const auto bytes_at=[&](std::uint64_t address,std::size_t size){
            std::vector<std::uint8_t> bytes(size);
            if(size){require_card(address!=0);memory.read(GuestAddress{address},bytes);}
            return bytes;
        };
        const auto guest_name=[&](std::uint64_t address,std::size_t limit){
            require_card(address!=0);
            return wide?read_utf16(memory,GuestAddress{address},limit):ansi_to_utf16(read_ansi(memory,address,limit));
        };
        const auto card_name_key=[&](std::u16string value){
            require_card(!value.empty() && value.size()<=255 && value.find(u'\\')==value.npos,invalid_value);
            return registry_text_fold(std::move(value));
        };
        const auto system_scope=[&]{return context && context->scope==SCARD_SCOPE_SYSTEM;};
        const auto scoped_roots=[&](std::u16string_view branch,bool system){
            initialize_tokens();
            std::vector<std::u16string> roots;
            if(!system){
                const auto sid=token_user_sid_string(effective_token_id());
                auto user=sid==token_user_sid_string(1)?std::u16string(1,1):std::u16string(1,3)+u"\\"+utf8_to_utf16(sid);
                user+=branch;
                roots.push_back(std::move(user));
            }
            auto machine=std::u16string(1,2)+std::u16string(branch);
            roots.push_back(machine);
            const auto view=registry_view_path(machine,RegistryView::Wow32);
            if(view!=machine)roots.push_back(view);
            return roots;
        };
        const auto catalog_roots=[&]{return scoped_roots(std::u16string(calais_path)+u"\\SmartCards",system_scope());};
        auto& registry=runtime_.registry;
        const auto reader_roots=[&](bool system){
            auto roots=scoped_roots(calais_path,system);
            for(auto& root:roots)root=registry_text_fold(std::move(root));
            return roots;
        };
        const auto readable=[this](const std::u16string& path){
            try{(void)registry_security_access(path,1U);}
            catch(const SecurityDescriptorError& error){
                if(error.code==5)return false;
                throw CardError{card_registry_status(error.code)};
            }
            return true;
        };
        const auto reader_snapshot=[this,readable](CardContext& target,std::span<const std::u16string> roots,bool groups){
            if(const auto error=snapshot_readers(target))throw CardError{error};
            auto& store=runtime_.registry;
            RegistryTransaction transaction(store,registry_file_,&registry_store_cache_,true);
            if(transaction.error)throw CardError{card_registry_status(transaction.error)};
            auto directory=read_directory(store,roots,target.readers,groups,readable);
            std::vector<std::pair<std::string,std::string>> visible;
            for(const auto& [_,reader]:directory.connected)visible.emplace_back(reader.display,reader.device);
            if(visible!=target.visible_readers){target.visible_readers=std::move(visible);++target.reader_generation;}
            return directory;
        };
        const auto find_type=[&](std::u16string_view key){
            for(auto root:catalog_roots()){
                root=registry_text_fold(std::move(root))+u"\\"+std::u16string(key);
                const auto found=registry.keys.find(root);
                if(found!=registry.keys.end())return found;
            }
            return registry.keys.end();
        };
        if(catalog){
            if(arg(0) || operation=="SCardIntroduceCardType" || operation=="SCardForgetCardType" ||
                operation=="SCardGetProviderId" || operation=="SCardListInterfaces")require_context();
            if(!registry_file_.empty() && !runtime_.network.external_io)return finish(no_service);
            const auto update=operation=="SCardIntroduceCardType" || operation=="SCardForgetCardType" ||
                operation=="SCardSetCardTypeProviderName";
            if(update){
                const auto display=guest_name(arg(1),256),key=card_name_key(display);
                const bool introduce=operation=="SCardIntroduceCardType",remove=operation=="SCardForgetCardType";
                std::vector<std::pair<std::u16string,std::optional<RegistryValue>>> values;
                if(introduce){
                    require_card(d(4)<=4096 && (!d(4) || arg(3)),invalid_value);
                    require_card(d(7)<=guest_atr_size && bool(arg(5))==bool(d(7)) && (!arg(6) || arg(5)),invalid_value);
                    if(arg(2)){
                        WindowsGuid guid{};
                        memory.read(GuestAddress{arg(2)},guid);
                        values.emplace_back(primary_provider,RegistryValue{1,utf16_bytes(windows_guid_text(guid))});
                    }
                    values.emplace_back(card_interfaces,RegistryValue{3,bytes_at(arg(3),std::size_t{d(4)}*sizeof(WindowsGuid))});
                    auto atr=bytes_at(arg(5),d(7));
                    auto mask=arg(6)?bytes_at(arg(6),d(7)):std::vector<std::uint8_t>(d(7),0xff);
                    values.emplace_back(u"ATR",RegistryValue{3,std::move(atr)});
                    values.emplace_back(u"ATRMask",RegistryValue{3,std::move(mask)});
                }else if(!remove){
                    const auto field=provider_field(d(2));
                    auto provider=guest_name(arg(3),4096);
                    if(field==primary_provider){
                        const auto guid=parse_windows_guid(provider,provider.starts_with(u'{'));
                        require_card(guid.has_value(),invalid_value);
                        provider=windows_guid_text(*guid);
                    }
                    values.emplace_back(field,RegistryValue{1,utf16_bytes(provider)});
                }
                std::u16string path;
                bool created=false;
                const auto error=transaction_registry_edit([&](bool& changed)->std::uint32_t{
                    const auto roots=catalog_roots();
                    const auto preferred=roots.front()+u"\\"+display;
                    path=registry_text_fold(preferred);
                    const auto visible=find_type(key);
                    if(!introduce){
                        if(remove){if(!registry.keys.contains(path))return 2;}
                        else {if(visible==registry.keys.end())return 2;path=visible->first;}
                    }
                    std::vector<std::pair<std::u16string,std::u16string>> levels;
                    if(introduce)levels=registry_levels(registry,path,preferred);
                    created=!levels.empty();
                    if(remove){
                        const auto descendants=path+u"\\";
                        const auto first=registry.keys.lower_bound(descendants);
                        if(first!=registry.keys.end() && first->first.starts_with(descendants))return 5;
                    }
                    const auto result=edit_registry_values(path,levels,values,remove,runtime_.system_filetime());
                    if(result)return result;
                    if(registry.keys.size()>4096 || registry.values>4096 || registry.bytes>16*buffer_limit)return 8;
                    changed=true;
                    return 0;
                });
                if(!error){
                    if(created || remove)poll_registry_notifications(false,path.substr(0,path.rfind(u'\\')),1,&memory);
                    if(!remove)poll_registry_notifications(false,path,4,&memory);
                }
                return finish(card_registry_status(error));
            }
            RegistryTransaction transaction(registry,registry_file_,&registry_store_cache_,true);
            if(transaction.error)return finish(card_registry_status(transaction.error));
            if(operation=="SCardListCards"){
                require_card(arg(5)!=0);
                require_card(!arg(2) || d(3)<=4096,invalid_value);
                const auto requested=arg(2)?bytes_at(arg(2),std::size_t{d(3)}*sizeof(WindowsGuid)):std::vector<std::uint8_t>{};
                const auto atr=arg(1)?bytes_at(arg(1),guest_atr_length(memory,arg(1))):std::vector<std::uint8_t>{};
                std::set<std::u16string> visited;
                std::vector<std::string> matches;
                for(auto root:catalog_roots()){
                    root=registry_text_fold(std::move(root));
                    const auto prefix=root+u"\\";
                    for(auto entry=registry.keys.lower_bound(prefix);entry!=registry.keys.end() && entry->first.starts_with(prefix);++entry){
                        const auto key=entry->first.substr(prefix.size());
                        if(key.find(u'\\')!=key.npos)continue;
                        if(!visited.insert(key).second)continue;
                        try{(void)registry_security_access(entry->first,1U);}
                        catch(const SecurityDescriptorError& error){if(error.code==5)continue;throw;}
                        const auto interfaces=card_binary(entry->second,card_interfaces);
                        const auto guid_size=sizeof(WindowsGuid);
                        bool supported=true;
                        for(std::size_t i=0;i<requested.size() && supported;i+=guid_size){
                            supported=false;
                            for(std::size_t j=0;j+guid_size<=interfaces.size();j+=guid_size)
                                if(std::memcmp(requested.data()+i,interfaces.data()+j,guid_size)==0){supported=true;break;}
                        }
                        if(!supported)continue;
                        if(!atr.empty() && !registered_atr(entry->second).matches(atr))continue;
                        const auto display=registry.display_names.find(entry->first);
                        matches.push_back(utf16_to_utf8(display==registry.display_names.end()?key:display->second));
                    }
                }
                const auto bytes=guest_strings(matches,wide);
                return finish(publish({{arg(4),arg(5),wide?2U:1U,bytes}}));
            }
            const auto entry=find_type(card_name_key(guest_name(arg(1),256)));
            if(entry==registry.keys.end())return finish(unknown_card);
            (void)registry_security_access(entry->first,1U);
            if(operation=="SCardListInterfaces"){
                require_card(arg(3)!=0);
                auto interfaces=card_binary(entry->second,card_interfaces);
                interfaces=interfaces.first(interfaces.size()/sizeof(WindowsGuid)*sizeof(WindowsGuid));
                return finish(publish({{arg(2),arg(3),sizeof(WindowsGuid),interfaces}}));
            }
            const auto field=operation=="SCardGetProviderId"?primary_provider:provider_field(d(2));
            const RegistryTextView view{registry,{},std::nullopt,false};
            auto provider=view.value_at(entry->first,std::u16string(field));
            std::optional<WindowsGuid> guid;
            if(field==primary_provider){
                if(provider)guid=parse_windows_guid(*provider,provider->starts_with(u'{'));
                else if(const auto bytes=card_binary(entry->second,primary_provider);bytes.size()==sizeof(WindowsGuid)){
                    guid.emplace();
                    std::ranges::copy(bytes,guid->begin());
                    provider=windows_guid_text(*guid);
                }
            }
            if(operation=="SCardGetProviderId"){
                require_card(arg(2)!=0);
                if(!guid)return finish(unsupported_feature);
                memory.write(GuestAddress{arg(2)},*guid);
                return finish(success);
            }
            require_card(arg(4) && (wide || arg(3)));
            if(!provider)return finish(unsupported_feature);
            auto bytes=utf16_bytes(*provider);
            if(!wide){
                const auto ansi=utf16_to_ansi(*provider);
                bytes.assign(ansi.begin(),ansi.end());
                bytes.push_back(0);
            }
            return finish(publish({{arg(3),arg(4),wide?2U:1U,bytes}},false));
        }
        if(name=="SCardReleaseContext"){
            require_context();
            ++context->cancellation;
            const auto error=win_status(pcsc().release(context->native));
            if(error && error!=invalid_handle)return finish(error);
            context->open=false;
            std::erase_if(owner->cards,[&](const auto& item){
                const auto& connection=*item.second;
                if(connection.context!=context)return false;
                owner->transactions.erase(item.first);
                if(const auto work=connection.work.lock();work && work->kind==CardWork::Kind::Begin)
                    work->stop.store(true,std::memory_order_release);
                return true;
            });
            for(const auto address:context->allocations)(void)free_heap(memory,address,state);
            context->allocations.clear();
            owner->contexts.erase(context_entry);
            return finish(error);
        }
        if(name=="SCardIsValidContext"){
            require_context();
            return finish(win_status(pcsc().valid(context->native)));
        }
        if(name=="SCardCancel"){
            require_context();
            const auto error=win_status(pcsc().cancel(context->native));
            if(!error)++context->cancellation;
            return finish(error);
        }
        if(name=="SCardFreeMemory"){
            if(arg(0))require_context();
            require_card(allocations().contains(arg(1)) && free_heap(memory,arg(1),state));
            allocations().erase(arg(1));
            return finish(success);
        }
        if(manage_readers){
            if(arg(0) || !introduce_group)require_context();
            const bool introduce=operation=="SCardIntroduceReader",forget=operation=="SCardForgetReader",
                forget_group=operation=="SCardForgetReaderGroup",add=operation=="SCardAddReaderToGroup";
            const auto display=guest_name(arg(1),256);
            require_card(!display.empty() && display.size()<=255,invalid_value);
            const auto key=registry_text_fold(display);
            const auto roots=reader_roots(!context || system_scope());
            const auto& root=roots.front();
            const auto reader_path=root+u"\\readers";
            std::u16string second;
            if(introduce || (!forget && !forget_group && !introduce_group)){
                const std::size_t limit=introduce?4096:256;
                second=guest_name(arg(2),limit);
                require_card(!second.empty() && second.size()<limit,invalid_value);
            }
            const auto group_key=introduce_group || forget_group?key:registry_text_fold(second);
            if(!introduce && !forget){
                require_card(group_key!=all_readers && group_key!=local_readers && group_key!=system_readers,invalid_value);
                if(introduce_group || forget_group)require_card(group_key!=default_readers,invalid_value);
            }else require_card(key!=registry_text_fold(utf8_to_utf16_lossy(pnp_reader)),invalid_value);

            if(introduce_group){
                // Windows 只在有成員時建立群組。這裡先核對登錄檔的建立權限。
                RegistryTransaction transaction(registry,registry_file_,&registry_store_cache_,true);
                if(transaction.error)return finish(card_registry_status(transaction.error));
                auto parent=root+u"\\reader groups";
                while(parent.size()>1 && !registry.keys.contains(parent))parent.resize(parent.rfind(u'\\'));
                (void)registry_security_access(parent,4U);
                return finish(success);
            }
            if(const auto error=snapshot_readers(*context))return finish(error);
            std::vector<std::pair<std::u16string,std::uint32_t>> mutations;
            const auto result=transaction_registry_edit([&](bool& changed)->std::uint32_t{
                const auto directory=read_directory(registry,roots,context->readers,true,readable);
                const auto inherited=read_directory(registry,std::span(roots).subspan(1),context->readers,true,readable);
                const auto edit=[&](const std::u16string& path,std::u16string_view name,const RegistryFields& values){
                    auto levels=registry_levels(registry,path,path);
                    if(!levels.empty())levels.back().second=name;
                    const auto error=edit_registry_values(path,levels,values,false,runtime_.system_filetime());
                    if(error)return error;
                    for(const auto& [created,_]:levels)mutations.emplace_back(created.substr(0,created.rfind(u'\\')),1);
                    mutations.emplace_back(path,4);
                    changed=true;
                    return 0U;
                };
                const auto edit_group=[&](std::u16string_view group,std::u16string_view label,const RegistryFields& values){
                    const auto path=reader_group_path(root,group);
                    const auto error=edit(path,label,values);
                    if(error || !registry.keys.at(path).empty())return error;
                    const auto prefix=path+u"\\";
                    const auto child=registry.keys.lower_bound(prefix);
                    if((child!=registry.keys.end() && child->first.starts_with(prefix)) || registry.hives.contains(path) ||
                        registry.classes.contains(path) || registry.volatile_keys.contains(path))return 0U;
                    try{
                        const auto removed=edit_registry_values(path,{},{},true,runtime_.system_filetime());
                        if(!removed)mutations.emplace_back(path.substr(0,path.rfind(u'\\')),1);
                        return removed;
                    }catch(const SecurityDescriptorError& security_error){
                        if(security_error.code!=5)throw;
                        return 0U; // 可編輯成員但沒有刪除登錄機碼的權限時，空群組仍不可列舉。
                    }
                };
                const auto check_limits=[&]{
                    return registry.keys.size()>4096 || registry.values>4096 || registry.bytes>output_limit?8U:0U;
                };
                if(introduce){
                    if(const auto known=directory.known.find(key);known!=directory.known.end()){
                        const auto device=registry_text_fold(utf8_to_utf16_lossy(known->second.device));
                        if(device!=registry_text_fold(second))throw CardError{duplicate_reader};
                    }
                    if(const auto error=edit(reader_path,u"Readers",{{display,RegistryValue{1,utf16_bytes(second)}}}))return error;
                    return check_limits();
                }
                const auto group=directory.groups.find(group_key);
                if(forget_group){
                    if(group==directory.groups.end() || !group->second.populated())return 2;
                    const auto path=reader_group_path(root,group_key);
                    RegistryFields values;
                    if(const auto existing=registry.keys.find(path);existing!=registry.keys.end())
                        for(const auto& [field,_]:existing->second)values.emplace_back(field,std::nullopt);
                    const auto base=inherited.groups.find(group_key);
                    if(base!=inherited.groups.end() && base->second.populated())values.emplace_back(u"",reader_flag(true));
                    if(const auto error=edit_group(group_key,group->second.display,values))return error;
                    return check_limits();
                }
                const bool listed=std::ranges::any_of(directory.groups,[&](const auto& row){return row.second.contains(key);});
                if(!directory.known.contains(key) && !listed)throw CardError{unknown_reader};
                if(forget){
                    const auto inherited_reader=inherited.known.find(key);
                    if(const auto error=edit(reader_path,u"Readers",{{display,inherited_reader==inherited.known.end()?
                        std::nullopt:std::optional<RegistryValue>{reader_flag(true)}}}))return error;
                    for(const auto& [group_name,info]:directory.groups){
                        if(!info.members.contains(key))continue;
                        const auto base=inherited.groups.find(group_name);
                        const bool below=group_name!=default_readers && base!=inherited.groups.end() && base->second.contains(key);
                        if(const auto error=edit_group(group_name,info.display,{{display,below?
                            std::optional<RegistryValue>{reader_flag(false)}:std::nullopt}}))return error;
                    }
                    return check_limits();
                }
                const bool member=directory.included(group_key,key);
                if(member==add){
                    if(!add)return 2;
                    return 0;
                }
                const auto label=group==directory.groups.end()?second:group->second.display;
                const auto entry=directory.known.find(key);
                const auto reader=entry==directory.known.end()?display:utf8_to_utf16_lossy(entry->second.display);
                const bool base=inherited.included(group_key,key);
                if(const auto error=edit_group(group_key,label,{{reader,base==add?std::nullopt:
                    std::optional<RegistryValue>{reader_flag(add)}}}))return error;
                return check_limits();
            });
            if(!result)for(const auto& [path,filter]:mutations)poll_registry_notifications(false,path,filter,&memory);
            return finish(result==2?unknown_reader:card_registry_status(result));
        }
        if(list_readers){
            if(arg(0))require_context();
            const bool groups=operation=="SCardListReaderGroups";
            const auto address=arg(groups?1:2),count=arg(groups?2:3);
            require_card(count!=0);
            const unsigned character_bytes=wide?2U:1U;
            CardContext implicit;
            if(!context){
                const auto error=win_status(pcsc().establish(SCARD_SCOPE_USER,nullptr,nullptr,&implicit.native));
                if(error)return finish(error);
                implicit.open=true;
            }
            std::vector<std::u16string> requested;
            if(!groups && arg(1)){
                auto cursor=arg(1);
                while(memory.load(GuestAddress{cursor},wide?16:8)){
                    require_card(requested.size()<128,invalid_value);
                    const auto group=guest_name(cursor,256);
                    requested.push_back(registry_text_fold(group));
                    cursor+=(wide?2*(group.size()+1):read_ansi(memory,cursor,256).size()+1);
                }
            }else if(!groups)requested.emplace_back(all_readers);
            const auto directory=reader_snapshot(context?*context:implicit,reader_roots(system_scope()),true);
            std::vector<std::string> listed;
            if(groups){
                for(const auto& [group_name,group]:directory.groups)
                    if(group.populated() && group_name!=all_readers && group_name!=local_readers && group_name!=system_readers && group_name!=default_readers)
                        listed.push_back(utf16_to_utf8(group.display));
                if(std::ranges::any_of(directory.known,[&](const auto& reader){return directory.included(default_readers,reader.first);}))
                    listed.push_back("SCard$DefaultReaders");
                if(!directory.connected.empty()){
                    listed.push_back("SCard$LocalReaders");
                    listed.push_back("SCard$SystemReaders");
                }
            }else{
                for(const auto& [key,reader]:directory.connected)
                    if(std::ranges::any_of(requested,[&](const auto& group){return directory.included(group,key);}))
                        listed.push_back(reader.display);
                if(listed.empty()){put(count,0);return finish(readers_unavailable);}
            }
            const auto bytes=guest_strings(listed,wide);
            return finish(publish({{address,count,character_bytes,bytes}}));
        }
        if(name.starts_with("SCardConnect")){
            require_context();
            require_card(arg(1) && arg(4) && arg(5));
            put_pointer(arg(4),0);
            put(arg(5),0);
            require_card(d(2)>=1 && d(2)<=3 && (d(3)&~0x10003U)==0,invalid_value);
            const auto reader=text(arg(1));
            const auto directory=reader_snapshot(*context,reader_roots(system_scope()),false);
            const auto* attached=directory.find(reader,wide);
            if(!attached)return finish(directory.find(reader,wide,false)?reader_unavailable:unknown_reader);
            require_card(owner->cards.size()<4096,no_memory);
            auto opened=std::make_shared<Card>();
            opened->context=context;
            opened->reader_name=attached->display;
            opened->device_name=attached->device;
            auto& native=*opened->connection;
            // PC/SC 會持有 context 的通訊鎖等待交易。每張卡有獨立宿主 context，客體 hContext 仍管理其生命週期。
            if(const auto error=win_status(pcsc().establish(context->scope,nullptr,nullptr,&native.channel.native)))return finish(error);
            native.channel.open=true;
            native.share=d(2);
            native.protocols=native_protocol(d(3));
            std::uint32_t active=0;
            if(const auto error=win_status(pcsc().connect(native.channel.native,attached->device.c_str(),native.share,native.protocols,&native.native,&active)))
                return finish(error);
            native.connected=true;
            const auto handle=runtime_.allocate_wait_handle();
            owner->cards.emplace(handle,opened);
            try{put_pointer(arg(4),handle);put(arg(5),win_protocol(active));}
            catch(...){owner->cards.erase(handle);throw;}
            return finish(success);
        }
        if(card_work){
            require_card_handle();
            const bool begin=name=="SCardBeginTransaction",end=name=="SCardEndTransaction";
            const auto disposition=begin?SCARD_LEAVE_CARD:d(1);
            require_card(disposition<=SCARD_EJECT_CARD,invalid_value);
            const auto handle=arg(0);
            if(begin || end){
                if(!pcsc().begin || !pcsc().end)return finish(no_service);
                const bool locked=owner->transactions.contains(handle);
                if(begin && locked)return finish(success);
                if(end && !locked)return finish(not_transacted);
            }
            const auto kind=begin?CardWork::Kind::Begin:end?CardWork::Kind::End:CardWork::Kind::Disconnect;
            const auto work=queue_card_work(card->connection,kind,disposition);
            card->work=work;
            const auto generation=context->cancellation;
            const auto sleep=resolve("kernel32.dll","Sleep").value;
            return nested_continuation(state,memory,name,
              [service,owner,card,handle,work,generation,sleep](GuestState& guest,GuestMemory& data)
                ->service_callback::Task<std::optional<std::uint32_t>>{
                const WindowsCall call(guest,data,service);
                auto status=work->result.load(std::memory_order_acquire);
                while(status==CardWork::pending){
                    if(!card->context->open || (work->kind==CardWork::Kind::Begin && generation!=card->context->cancellation)){
                        work->stop.store(true,std::memory_order_release);
                        call.return_to(guest,cancelled);
                        co_return std::optional<std::uint32_t>{};
                    }
                    (void)co_await service_callback::call(sleep,{10});
                    status=work->result.load(std::memory_order_acquire);
                }
                if(work->kind==CardWork::Kind::Begin){
                    if(!card->context->open || generation!=card->context->cancellation)status=cancelled;
                    if(status==success){
                        try{
                            owner->transactions.insert(handle);
                            card->transaction_deadline=CardClock::now()+transaction_idle_period;
                            work->claimed=true;
                        }catch(const std::bad_alloc&){status=no_memory;}
                    }
                }else if(work->kind==CardWork::Kind::End){
                    if(!status || status==reset_card || status==invalid_handle || status==reader_unavailable)
                        owner->transactions.erase(handle);
                    if(status==reset_card)card->reset_required=true;
                }else if(!status || status==invalid_handle){
                    owner->transactions.erase(handle);
                    owner->cards.erase(handle);
                }
                call.return_to(guest,status);
                co_return std::optional<std::uint32_t>{};
              });
        }
        if(name=="SCardReconnect"){
            require_card_handle();
            require_card(arg(4)!=0);
            put(arg(4),0);
            require_card(d(1)>=1 && d(1)<=3 && (d(2)&~0x10003U)==0 && d(3)<=3,invalid_value);
            std::uint32_t active=0;
            auto& native=*card->connection;
            const auto protocol=native_protocol(d(2));
            const auto error=win_status(pcsc().reconnect(native.native,d(1),protocol,d(3),&active));
            if(!error){
                card->reset_required=false;
                native.share=d(1);
                native.protocols=protocol;
                put(arg(4),win_protocol(active));
            }
            return finish(error);
        }
        if(operation=="SCardGetStatusChange" || operation=="SCardLocateCards" || operation=="SCardLocateCardsByATR"){
            require_context();
            const bool status_change=operation=="SCardGetStatusChange",by_atr=operation=="SCardLocateCardsByATR";
            const auto count=d(by_atr?4:3),milliseconds=d(1);
            const auto stride=2*unit+12+guest_atr_size;
            if(!count)return finish(success);
            const auto address=arg(by_atr?3:2);
            require_card(address && count<=1024);
            memory.check(GuestAddress{address},std::size_t{count}*stride,Access::Read);
            memory.check(GuestAddress{address},std::size_t{count}*stride,Access::Write);
            std::vector<ReaderWatch> watches(count);
            for(unsigned i=0;i<count;++i){
                const auto at=address+std::uint64_t{i}*stride;
                watches[i].current=word(at+2*unit);
                if(!(watches[i].current&SCARD_STATE_IGNORE))
                    watches[i].name=text(memory.load(GuestAddress{at},bits));
            }
            const auto roots=reader_roots(system_scope());
            if(!status_change){
                std::vector<CardAtr> patterns;
                if(by_atr){
                    constexpr auto mask_stride=4+2*guest_atr_size;
                    require_card(arg(1) && d(2) && d(2)<=1024);
                    memory.check(GuestAddress{arg(1)},std::size_t{d(2)}*mask_stride,Access::Read);
                    for(unsigned i=0;i<d(2);++i){
                        const auto row=arg(1)+i*mask_stride;
                        const auto size=word(row);
                        require_card(size && size<=guest_atr_size,invalid_value);
                        patterns.push_back({bytes_at(row+4,size),bytes_at(row+4+guest_atr_size,size)});
                    }
                }else{
                    require_card(arg(1)!=0);
                    RegistryTransaction transaction(registry,registry_file_,&registry_store_cache_,true);
                    if(transaction.error)return finish(card_registry_status(transaction.error));
                    auto cursor=arg(1);
                    for(std::size_t i=0;memory.load(GuestAddress{cursor},wide?16:8);++i){
                        require_card(i<1024,invalid_value);
                        const auto card_name=guest_name(cursor,256);
                        const auto entry=find_type(card_name_key(card_name));
                        if(entry==registry.keys.end())return finish(unknown_card);
                        (void)registry_security_access(entry->first,1U);
                        auto atr=registered_atr(entry->second);
                        if(!atr.bytes.empty())patterns.push_back(std::move(atr));
                        cursor+=(wide?card_name.size()+1:read_ansi(memory,cursor,256).size()+1)*(wide?2:1);
                    }
                }
                const auto directory=reader_snapshot(*context,roots,false);
                const auto result=poll_readers(*context,directory,watches,wide);
                if(result!=success && result!=timeout)return finish(result);
                for(auto& watch:watches){
                    if((watch.events&SCARD_STATE_PRESENT) && std::ranges::any_of(patterns,[&](const auto& atr){return atr.matches(watch.atr);}))
                        watch.events|=SCARD_STATE_ATRMATCH;
                    else watch.events&=~static_cast<std::uint32_t>(SCARD_STATE_ATRMATCH);
                    if((watch.events^watch.current)&SCARD_STATE_ATRMATCH)watch.events|=SCARD_STATE_CHANGED;
                }
                write_watches(memory,address,unit,watches);
                return finish(success);
            }
            const auto generation=context->cancellation;
            const auto sleep=resolve("kernel32.dll","Sleep").value;
            return nested_continuation(state,memory,"SCardGetStatusChange",
              [service,context,watches=std::move(watches),generation,sleep,milliseconds,address,unit,wide,roots,reader_snapshot]
              (GuestState& guest,GuestMemory& data) mutable ->service_callback::Task<std::optional<std::uint32_t>>{
                const WindowsCall call(guest,data,service);
                auto result=timeout;
                const auto deadline=std::chrono::steady_clock::now()+std::chrono::milliseconds(milliseconds);
                try{
                    for(;;){
                        if(!context->open || context->cancellation!=generation){result=cancelled;break;}
                        const auto directory=reader_snapshot(*context,roots,false);
                        result=poll_readers(*context,directory,watches,wide);
                        const auto remaining=std::chrono::ceil<std::chrono::milliseconds>(deadline-std::chrono::steady_clock::now()).count();
                        if(result!=timeout || (milliseconds!=UINT32_MAX && remaining<=0))break;
                        const auto delay=milliseconds==UINT32_MAX?25:std::min<std::int64_t>(remaining,25);
                        (void)co_await service_callback::call(sleep,{static_cast<std::uint64_t>(delay)});
                    }
                    if(result==success || result==timeout)write_watches(data,address,unit,watches);
                }catch(const MemoryFault&){result=invalid_parameter;}
                catch(const std::bad_alloc&){result=no_memory;}
                catch(const CardError& error){result=error.code;}
                call.return_to(guest,result);
                co_return std::optional<std::uint32_t>{};
              });
        }
        if(name=="SCardState" || name.starts_with("SCardStatus")){
            require_card_handle();
            const bool state_only=name=="SCardState";
            const auto state_out=arg(state_only?1:3),protocol_out=arg(state_only?2:4);
            if(state_out)memory.check(GuestAddress{state_out},4,Access::Write);
            if(protocol_out)memory.check(GuestAddress{protocol_out},4,Access::Write);
            std::array<std::uint8_t,MAX_ATR_SIZE> atr{};
            std::vector<char> native_name(256);
            std::uint32_t names_length=static_cast<std::uint32_t>(native_name.size()),card_state=0,protocol=0,atr_length=atr.size();
            auto error=win_status(pcsc().status(card->connection->native,native_name.data(),&names_length,&card_state,&protocol,atr.data(),&atr_length));
            if(error==insufficient_buffer && names_length>native_name.size() && names_length<=buffer_limit){
                native_name.resize(names_length);
                atr_length=atr.size();
                error=win_status(pcsc().status(card->connection->native,native_name.data(),&names_length,&card_state,&protocol,atr.data(),&atr_length));
            }
            if(error)return finish(error);
            require_card(names_length<=native_name.size() && atr_length<=atr.size(),invalid_value);
            if(state_out)put(state_out,win_card_state(card_state));
            if(protocol_out)put(protocol_out,win_protocol(protocol));
            const auto atr_bytes=std::span(atr).first(atr_length);
            if(state_only)return finish(publish({{arg(3),arg(4),1,atr_bytes}}));
            auto names=native_strings(std::span(native_name).first(names_length));
            if(card->reader_name!=card->device_name)names={card->reader_name};
            const auto bytes=guest_strings(names,wide);
            return finish(publish({{arg(1),arg(2),wide?2U:1U,bytes},{arg(5),arg(6),1,atr_bytes}}));
        }
        if(name=="SCardGetAttrib"){
            require_card_handle();
            require_card(arg(3)!=0);
            // Windows 安裝程式以裝置名稱屬性作為 SCardIntroduceReader 的目標。
            const auto attribute=d(1);
            if(attribute>=0x7fff0003U && attribute<=0x7fff0006U){
                const auto& reader=(attribute&1U)?card->reader_name:card->device_name;
                const auto utf16=utf8_to_utf16_lossy(reader);
                auto value=utf16_bytes(utf16);
                if(attribute<0x7fff0005U){
                    const auto ansi=utf16_to_ansi(utf16);
                    value.assign(ansi.begin(),ansi.end());
                    value.push_back(0);
                }
                return finish(publish({{arg(2),arg(3),1,value}}));
            }
            std::uint32_t size=256;
            std::vector<std::uint8_t> value(size);
            auto error=win_status(pcsc().get_attr(card->connection->native,d(1),value.data(),&size));
            if(error==insufficient_buffer && size>value.size() && size<=buffer_limit){
                value.resize(size);
                error=win_status(pcsc().get_attr(card->connection->native,d(1),value.data(),&size));
            }
            if(error)return finish(error);
            require_card(size<=value.size(),invalid_value);
            return finish(publish({{arg(2),arg(3),1,std::span(value).first(size)}}));
        }
        if(name=="SCardSetAttrib"){
            require_card_handle();
            require_card(d(3)<=buffer_limit && (arg(2) || !d(3)));
            std::vector<std::uint8_t> value(d(3));
            if(!value.empty())memory.read(GuestAddress{arg(2)},value);
            return finish(win_status(pcsc().set_attr(card->connection->native,d(1),value.data(),d(3))));
        }
        if(name=="SCardControl"){
            require_card_handle();
            require_card(d(3)<=buffer_limit && d(5)<=buffer_limit && (arg(2) || !d(3)) && (arg(4) || !d(5)));
            if(arg(6))memory.check(GuestAddress{arg(6)},4,Access::Write);
            if(d(5))memory.check(GuestAddress{arg(4)},d(5),Access::Write);
            std::vector<std::uint8_t> input(d(3)),output(d(5));
            if(!input.empty())memory.read(GuestAddress{arg(2)},input);
            // SCARD_CTL_CODE 在 Windows 是 FILE_DEVICE_SMARTCARD；PC/SC 使用其 function number。
            const auto control=d(1);
            require_card((control&0xffff0003U)==0x00310000U,invalid_value);
            const auto native_code=0x42000000U+((control>>2)&0x3fffU);
            std::uint32_t written=0;
            const auto error=win_status(pcsc().control(card->connection->native,native_code,input.data(),d(3),output.data(),d(5),&written));
            if(arg(6))put(arg(6),written);
            if(!error){
                require_card(written<=output.size(),invalid_value);
                if(written)memory.write(GuestAddress{arg(4)},std::span(output).first(written));
            }
            return finish(error);
        }
        if(name=="SCardTransmit"){
            require_card_handle();
            require_card(arg(1) && arg(6) && d(3)<=buffer_limit && (arg(2) || !d(3)));
            memory.check(GuestAddress{arg(6)},4,Access::Write);
            const auto send_pci_length=word(arg(1)+4),receive_length=word(arg(6));
            require_card(send_pci_length>=8 && send_pci_length<=buffer_limit && receive_length<=buffer_limit && (arg(5) || !receive_length));
            const auto receive_pci_length=arg(4)?word(arg(4)+4):0U;
            require_card(!arg(4) || (receive_pci_length>=8 && receive_pci_length<=buffer_limit));
            if(arg(4))memory.check(GuestAddress{arg(4)},receive_pci_length,Access::Write);
            if(receive_length)memory.check(GuestAddress{arg(5)},receive_length,Access::Write);
            std::vector<std::uint8_t> send_info(send_pci_length),receive_info(receive_pci_length),
                send_data(d(3)),receive_data(receive_length);
            memory.read(GuestAddress{arg(1)},send_info);
            if(arg(4))memory.read(GuestAddress{arg(4)},receive_info);
            if(!send_data.empty())memory.read(GuestAddress{arg(2)},send_data);
            auto* send=reinterpret_cast<SCARD_IO_REQUEST*>(send_info.data());
            auto* receive=arg(4)?reinterpret_cast<SCARD_IO_REQUEST*>(receive_info.data()):nullptr;
            send->dwProtocol=native_protocol(send->dwProtocol);
            if(receive)receive->dwProtocol=native_protocol(receive->dwProtocol);
            auto length=receive_length;
            const auto error=win_status(pcsc().transmit(card->connection->native,send,send_data.data(),d(3),receive,receive_data.data(),&length));
            put(arg(6),length);
            if(!error){
                require_card(length<=receive_data.size(),invalid_value);
                if(length)memory.write(GuestAddress{arg(5)},std::span(receive_data).first(length));
                if(receive){
                    const auto size=receive->cbPciLength;
                    require_card(size>=8 && size<=receive_info.size(),invalid_value);
                    receive->dwProtocol=win_protocol(receive->dwProtocol);
                    memory.write(GuestAddress{arg(4)},std::span(receive_info).first(size));
                }
            }
            return finish(error);
        }
    }catch(const CardError& error){if(access_event){last_error_=error.code==no_memory?8:31;return finish(0);}return finish(error.code);}
    catch(const SecurityDescriptorError& error){return finish(card_registry_status(error.code));}
    catch(const MemoryFault&){return finish(invalid_parameter);}
    catch(const std::bad_alloc&){if(access_event){last_error_=8;return finish(0);}return finish(no_memory);}
    catch(const std::invalid_argument&){return finish(invalid_value);}
    throw HostCallFault("未知的智慧卡服務");
#endif
}
}
