// mfplay.dll：MFPCreateMediaPlayer 與 IMFPMediaPlayer／IMFPMediaItem。
// - 播放沿用媒體基礎既有的媒體工作階段（MFCreateMediaSession）、來源解析器與音訊／視訊呈現器啟用物件，
//   經客體 COM 介面組成拓撲，不另建播放流程；視訊解碼與呈現（硬體解碼、Metal 呈現）由既有視訊呈現器負責。
// - 事件：預設在建立播放器的執行緒上，以訊息專用視窗遞送給 IMFPMediaPlayerCallback（應用程式須處理訊息）；
//   MFP_OPTION_FREE_THREADED_CALLBACK 時改在媒體基礎工作佇列遞送。Shutdown 之後不再遞送。
// - CreateMediaItemFromURL／FromObject 的非同步模式（fSync=FALSE）在呼叫中解析來源，MEDIAITEM_CREATED 仍以非同步遞送。
// - 效果（InsertEffect）在下次 SetMediaItem 時以轉換節點接在對應主類型的串流；主類型由 MFT 的輸入型別或
//   啟用物件的 MFT_INPUT_TYPES_Attributes 判斷。目前的媒體工作階段不支援轉換節點：非選用效果會讓 SetMediaItem
//   失敗（MEDIAITEM_SET 的 hrEvent），選用效果則捨棄後重試一次；主類型無法判斷的非選用效果視為不支援。
// - SetStreamSink 的接收器必須是媒體工作階段能使用的啟用物件。SetStartStopPosition 的停止位置在下次 SetMediaItem
//   時套用（MF_TOPONODE_MEDIASTOP），開始位置在自停止狀態 Play 時套用。
// - 音量、平衡、靜音與視訊來源矩形、長寬比模式、邊框色先保存在播放器，設定媒體項目後套用到工作階段的服務。
// - 事件標頭的 pPropertyStore 一律為 NULL；不會發出 MFP_EVENT_TYPE_ACQUIRE_USER_CREDENTIAL（沒有需認證的網路來源）。
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/windows_gui_abi.hpp"
#include "x64arm/windows_runtime.hpp"
#include "mf_interfaces.hpp"
#include "service_callback_task.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace x64arm {
namespace {
using Guid=mf::Guid;
using Task=service_callback::Task<std::uint64_t>;
struct Failure {std::uint32_t code;};
[[noreturn]] void fail(std::uint32_t code){throw Failure{code};}
void need(bool ok,std::uint32_t code){if(!ok)fail(code);}
bool failed(std::uint64_t hr){return (hr&0x80000000ULL)!=0;}

constexpr std::uint32_t e_invalidarg=0x80070057U,e_outofmemory=0x8007000EU,e_pointer=0x80004003U,e_nointerface=0x80004002U,
    e_notimpl=0x80004001U,e_fail=0x80004005U;
constexpr std::uint32_t mf_e_shutdown=0xC00D3E85U,mf_e_invalidrequest=0xC00D36B2U,mf_e_not_found=0xC00D36D5U,
    mf_e_attribute_not_found=0xC00D36E6U,mf_e_out_of_range=0xC00D3702U,mf_e_topo_unsupported=0xC00D5214U,mf_e_invalid_stream_number=0xC00D36B3U;
// MFP_MEDIAPLAYER_STATE
constexpr std::uint32_t state_empty=0,state_stopped=1,state_playing=2,state_paused=3,state_shutdown=4;
// MFP_EVENT_TYPE
constexpr std::uint32_t ev_play=0,ev_pause=1,ev_stop=2,ev_position_set=3,ev_rate_set=4,ev_item_created=5,ev_item_set=6,ev_frame_step=7,
    ev_item_cleared=8,ev_mf=9,ev_error=10,ev_playback_ended=11;
// MediaEventType
constexpr std::uint32_t me_error=1,me_topology_set=101,me_started=103,me_paused=104,me_stopped=105,me_closed=106,me_ended=107,
    me_rate_changed=108,me_topology_status=111;
constexpr std::uint32_t wm_mfplay_events=0xB7F0;
constexpr std::u16string_view window_class=u"AppleJuiceMFPlayEvents";

constexpr Guid iid_player=mf::guid(0xa714590a,0x58af,0x430a,{0x85,0xbf,0x44,0xf5,0xec,0x83,0x8d,0x85});
constexpr Guid iid_item=mf::guid(0x90eb3e6b,0xecbf,0x45cc,{0xb1,0xda,0xc6,0xfe,0x3e,0xa7,0x0d,0x57});
constexpr Guid iid_async_callback=mf::guid(0xa27003cf,0x2354,0x4f2a,{0x8d,0x6a,0xab,0x7c,0xff,0x15,0x43,0x7e});
constexpr Guid iid_media_source=mf::guid(0x279a808d,0xaec7,0x40c8,{0x9c,0x6b,0xa6,0xb4,0x92,0xc7,0x8a,0x66});
constexpr Guid iid_byte_stream=mf::guid(0xad4c1b00,0x4bf7,0x422f,{0x91,0x75,0x75,0x66,0x93,0xd9,0x13,0x0d});
constexpr Guid iid_display_control=mf::guid(0xa490b1e4,0xab84,0x4d31,{0xa1,0xb2,0x18,0x1e,0x03,0xb1,0x07,0x7a});
constexpr Guid iid_stream_sink=mf::guid(0x0a97b3cf,0x8e7c,0x4a3d,{0x8f,0x8c,0x0c,0x84,0x3d,0xc2,0x47,0xfb});
constexpr Guid iid_property_store=mf::guid(0x886d8eeb,0x8cf2,0x4446,{0x8d,0x02,0xcd,0xba,0x1d,0xbd,0xcf,0x99});
constexpr Guid property_handler_service=mf::guid(0xa3face02,0x32b8,0x41dd,{0x90,0xe7,0x5f,0xef,0x7c,0x89,0x91,0xb5});
constexpr Guid mft_input_types=mf::guid(0x4276c9b1,0x759d,0x4bf3,{0x9c,0xd0,0x0d,0x72,0x3d,0x13,0x8f,0x96});

// 送給工作階段、等待對應事件的命令。
enum class Op {Play,Seek,SeekPause,Step,Pause,PauseSeek,PauseStep,Stop};
struct Pending {std::uint32_t type{},hr{},state{},mf_type{};std::uint64_t item{},mf_event{},user_data{};float rate{};};
struct Effect {std::uint64_t object{};bool optional{};};
struct Player {
    std::uint32_t state{state_empty},options{};
    std::uint64_t callback{},video_window{},session{},events{},notify{},window{};
    std::uint64_t item{},setting{};            // 目前的媒體項目、設定中的媒體項目（各持有一個參考）
    bool shutdown{},auto_play{},clearing{},retry_optional{},had_optional{},delivering{},posted{},wake_pending{};
    std::deque<Op> ops;std::optional<std::int64_t> seek;
    float rate{1},volume{1},balance{0};bool mute{};
    std::uint32_t aspect{1},border{};std::array<float,4> source{0,0,1,1};
    std::vector<Effect> effects;std::deque<Pending> queue;
};
struct Item {
    std::uint64_t player{},player_serial{},object{},source{},pd{},user_data{};
    std::u16string url;bool has_url{},owns_source{};
    bool has_start{},has_stop{};std::int64_t start{},stop{};
    std::map<std::uint32_t,std::uint64_t> sinks;
};
enum class Kind {Player,Item,Callback};
struct Object {Kind kind{};std::uint32_t refs{1};std::uint64_t serial{};Player player;Item item;std::uint64_t owner{},owner_serial{};bool notify{};};
std::string_view family_of(Kind k){
    switch(k){
    case Kind::Player:return "internal-mfplay-player";
    case Kind::Item:return "internal-mfplay-item";
    default:return "internal-mfplay-callback";
    }
}
service_callback::BasicCall<std::uint64_t> guest_call(std::uint64_t target,std::vector<std::uint64_t> args,std::uint32_t floating,std::uint32_t wide){
    GuestCallback spec{};spec.target=target;spec.arguments=std::move(args);spec.floating_arguments=floating;spec.wide_arguments=wide;
    return service_callback::call_native(std::move(spec));
}
}

struct MfPlayState {std::map<std::uint64_t,Object> objects;std::map<std::string,std::uint64_t,std::less<>> vtables;std::map<std::uint64_t,std::uint64_t> windows;std::uint64_t next_serial{1};};

std::span<const WindowsServiceDescriptor> mfplay_service_descriptors(){
    static constexpr WindowsServiceDescriptor rows[]{
        // MFPCreateMediaPlayer(pwszURL, fStartPlayback, creationOptions, pCallback, hWnd, ppMediaPlayer)
        {"mfplay.dll","MFPCreateMediaPlayer",6},
        // IMFPMediaPlayer
        {"internal-mfplay-player","QueryInterface",3},{"internal-mfplay-player","AddRef",1},{"internal-mfplay-player","Release",1},
        {"internal-mfplay-player","Play",1},{"internal-mfplay-player","Pause",1},{"internal-mfplay-player","Stop",1},{"internal-mfplay-player","FrameStep",1},
        {"internal-mfplay-player","SetPosition",3},{"internal-mfplay-player","GetPosition",3},{"internal-mfplay-player","GetDuration",3},
        {"internal-mfplay-player","SetRate",2},{"internal-mfplay-player","GetRate",2},{"internal-mfplay-player","GetSupportedRates",4},
        {"internal-mfplay-player","GetState",2},{"internal-mfplay-player","CreateMediaItemFromURL",5},{"internal-mfplay-player","CreateMediaItemFromObject",5},
        {"internal-mfplay-player","SetMediaItem",2},{"internal-mfplay-player","ClearMediaItem",1},{"internal-mfplay-player","GetMediaItem",2},
        {"internal-mfplay-player","GetVolume",2},{"internal-mfplay-player","SetVolume",2},{"internal-mfplay-player","GetBalance",2},
        {"internal-mfplay-player","SetBalance",2},{"internal-mfplay-player","GetMute",2},{"internal-mfplay-player","SetMute",2},
        {"internal-mfplay-player","GetNativeVideoSize",3},{"internal-mfplay-player","GetIdealVideoSize",3},{"internal-mfplay-player","SetVideoSourceRect",2},
        {"internal-mfplay-player","GetVideoSourceRect",2},{"internal-mfplay-player","SetAspectRatioMode",2},{"internal-mfplay-player","GetAspectRatioMode",2},
        {"internal-mfplay-player","GetVideoWindow",2},{"internal-mfplay-player","UpdateVideo",1},{"internal-mfplay-player","SetBorderColor",2},
        {"internal-mfplay-player","GetBorderColor",2},{"internal-mfplay-player","InsertEffect",3},{"internal-mfplay-player","RemoveEffect",2},
        {"internal-mfplay-player","RemoveAllEffects",1},{"internal-mfplay-player","Shutdown",1},
        // IMFPMediaItem
        {"internal-mfplay-item","QueryInterface",3},{"internal-mfplay-item","AddRef",1},{"internal-mfplay-item","Release",1},
        {"internal-mfplay-item","GetMediaPlayer",2},{"internal-mfplay-item","GetURL",2},{"internal-mfplay-item","GetObject",2},
        {"internal-mfplay-item","GetUserData",2},{"internal-mfplay-item","SetUserData",2},{"internal-mfplay-item","GetStartStopPosition",5},
        {"internal-mfplay-item","SetStartStopPosition",5},{"internal-mfplay-item","HasVideo",3},{"internal-mfplay-item","HasAudio",3},
        {"internal-mfplay-item","IsProtected",2},{"internal-mfplay-item","GetDuration",3},{"internal-mfplay-item","GetNumberOfStreams",2},
        {"internal-mfplay-item","GetStreamSelection",3},{"internal-mfplay-item","SetStreamSelection",3},{"internal-mfplay-item","GetStreamAttribute",4},
        {"internal-mfplay-item","GetPresentationAttribute",3},{"internal-mfplay-item","GetCharacteristics",2},{"internal-mfplay-item","SetStreamSink",3},
        {"internal-mfplay-item","GetMetadata",2},
        // IMFAsyncCallback（工作階段事件；FREE_THREADED 時的事件遞送）
        {"internal-mfplay-callback","QueryInterface",3},{"internal-mfplay-callback","AddRef",1},{"internal-mfplay-callback","Release",1},
        {"internal-mfplay-callback","GetParameters",3},{"internal-mfplay-callback","Invoke",2},
        // 事件視窗
        {"internal-mfplay-window","WindowProc",4},
    };
    return rows;
}

std::optional<std::uint32_t> WindowsServices::invoke_mfplay(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(!mfplay_)mfplay_=std::make_shared<MfPlayState>();
    return nested_continuation(state,memory,service.symbol,[this,service](GuestState& gs,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
    const WindowsCall call(gs,m,service);
    const std::string_view family=service.family,name=service.symbol;
    std::vector<std::uint64_t> a;for(unsigned i=0;i<service.arguments;++i)a.push_back(call(i));
    const auto arg=[&](unsigned i){return i<a.size()?a[i]:0;};
    const auto holder=mfplay_;auto& s=*holder;
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const std::uint64_t mask=x86_?0xFFFFFFFFULL:~0ULL;
    const auto u32=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
    const auto float_arg=[&](unsigned i){
        if(x86_)return std::bit_cast<float>(u32(i));
        float v=0;std::memcpy(&v,gs.xmm[i].data(),4);return v;
    };
    const auto fbits=[](float v){return std::uint64_t{std::bit_cast<std::uint32_t>(v)};};
    const auto store32=[&](std::uint64_t p,std::uint32_t v){m.store(GuestAddress{p},32,v);};
    const auto load32=[&](std::uint64_t p){return static_cast<std::uint32_t>(m.load(GuestAddress{p},32));};
    const auto store64=[&](std::uint64_t p,std::uint64_t v){m.store(GuestAddress{p},64,v);};
    const auto load64=[&](std::uint64_t p){return m.load(GuestAddress{p},64);};
    const auto put_pointer=[&](std::uint64_t p,std::uint64_t v){m.store(GuestAddress{p},bits,v);};
    const auto get_pointer=[&](std::uint64_t p){return m.load(GuestAddress{p},bits)&mask;};
    const auto read_guid=[&](std::uint64_t p){need(p!=0,e_pointer);Guid g{};m.read(GuestAddress{p},g);return g;};
    const auto out=[&](std::uint64_t p){need(p!=0,e_pointer);put_pointer(p,0);};
    const unsigned pv_size=x86_?16U:24U;
    // PROPVARIANT：VT_I8 寫入、讀取（VT_EMPTY 為 nullopt）。
    const auto write_i8=[&](std::uint64_t p,std::int64_t v){m.fill(GuestAddress{p},0,pv_size);m.store(GuestAddress{p},16,20);store64(p+8,static_cast<std::uint64_t>(v));};
    const auto write_empty=[&](std::uint64_t p){m.fill(GuestAddress{p},0,pv_size);};
    const auto write_ui8=[&](std::uint64_t p,std::uint64_t v){m.fill(GuestAddress{p},0,pv_size);m.store(GuestAddress{p},16,21);store64(p+8,v);};
    const auto read_position=[&](std::uint64_t p)->std::optional<std::int64_t>{
        need(p!=0,e_pointer);const auto vt=static_cast<std::uint32_t>(m.load(GuestAddress{p},16));
        if(vt==0)return std::nullopt;
        need(vt==20,e_invalidarg);const auto v=static_cast<std::int64_t>(load64(p+8));need(v>=0,e_invalidarg);return v;
    };
    const auto zero_guid=[&](std::uint64_t p){need(read_guid(p)==Guid{},e_invalidarg);};

    const auto vtable=[&](Kind kind)->std::uint64_t{
        const auto f=family_of(kind);
        if(const auto found=s.vtables.find(f);found!=s.vtables.end())return found->second;
        std::vector<std::string_view> methods;for(const auto& row:mfplay_service_descriptors())if(row.family==f)methods.push_back(row.symbol);
        const auto table=runtime_allocate(m,std::vector<std::uint8_t>(methods.size()*unit,0));need(table!=0,e_outofmemory);
        for(std::size_t i=0;i<methods.size();++i)m.store(GuestAddress{table+i*unit},bits,resolve(f,methods[i]).value);
        s.vtables.emplace(std::string(f),table);return table;
    };
    const auto create=[&](Object o)->std::uint64_t{
        const auto table=vtable(o.kind);need(s.objects.size()<65536,e_outofmemory);
        const auto block=allocate_heap(m,unit);need(block!=0,e_outofmemory);
        m.store(GuestAddress{block},bits,table);o.serial=s.next_serial++;s.objects.emplace(block,std::move(o));return block;
    };
    const auto find=[&](std::uint64_t block,Kind kind)->Object*{
        const auto f=s.objects.find(block);return f!=s.objects.end() && f->second.kind==kind?&f->second:nullptr;
    };
    const auto hold=[&](std::uint64_t block){if(const auto f=s.objects.find(block);f!=s.objects.end())++f->second.refs;};

    // ---- 同步錯誤轉 HRESULT（協程輔助函式不往外丟，呼叫端一定能放開已取得的客體介面） ----
    const auto code_of=[&](auto&& body)->std::uint32_t{
        try{body();return 0;}
        catch(const Failure& f){return f.code;}
        catch(const MemoryFault&){return e_pointer;}
        catch(const std::bad_alloc&){return e_outofmemory;}
        catch(const std::length_error&){return e_outofmemory;}
        catch(const std::invalid_argument&){return e_invalidarg;}
        catch(const std::exception&){return e_fail;}
    };
    // 客體暫存槽：介面輸出、32 位元輸出、BOOL、GUID×2、PROPVARIANT、矩形／浮點陣列、64 位元輸出。
    constexpr std::uint64_t at_out=0,at_u32=8,at_bool=12,at_guid=16,at_guid2=32,at_pv=48,at_rect=72,at_floats=88,at_time=104,scratch_size=112;
    std::uint64_t scratch=0;
    struct ScratchGuard {std::function<void()> release;~ScratchGuard(){release();}} guard{[&]{if(scratch)(void)free_heap(m,scratch,gs);}};
    const auto ensure=[&]{if(!scratch){scratch=allocate_heap(m,scratch_size);need(scratch!=0,e_outofmemory);m.fill(GuestAddress{scratch},0,scratch_size);}};
    const auto slot=[&](std::uint64_t offset){return scratch+offset;};

    // ---- 客體 COM 呼叫 ----
    const auto com=[&](std::uint64_t object,unsigned index,std::vector<std::uint64_t> args,std::uint32_t floating=0,std::uint32_t wide=0)->Task{
        if(!object)co_return std::uint64_t{e_pointer};
        std::uint64_t fn=0;
        if(const auto error=code_of([&]{const auto table=get_pointer(object);fn=table?get_pointer(table+std::uint64_t{index}*unit):0;}))co_return std::uint64_t{error};
        if(!fn)co_return std::uint64_t{e_pointer};
        args.insert(args.begin(),object);
        co_return (co_await guest_call(fn,std::move(args),floating,x86_?wide:0U))&0xffffffffULL;
    };
    const auto api=[&](std::string_view f,std::string_view symbol,std::vector<std::uint64_t> args)->Task{
        co_return co_await service_callback::call_value(resolve(f,symbol).value,std::move(args));
    };
    const auto api_hr=[&](std::string_view f,std::string_view symbol,std::vector<std::uint64_t> args)->Task{
        co_return (co_await api(f,symbol,std::move(args)))&0xffffffffULL;
    };
    const auto release=[&](std::uint64_t object)->Task{if(!object)co_return std::uint64_t{0};co_return co_await com(object,2,{});};
    // 介面指標輸出（out 參數在最後）的方法。
    const auto get_out=[&](std::uint64_t object,unsigned index,std::vector<std::uint64_t> before,std::uint64_t& result)->Task{
        result=0;
        if(const auto error=code_of([&]{ensure();put_pointer(slot(at_out),0);}))co_return std::uint64_t{error};
        before.push_back(slot(at_out));
        const auto hr=co_await com(object,index,std::move(before));
        if(const auto error=code_of([&]{result=get_pointer(slot(at_out));}))co_return std::uint64_t{error};
        if(failed(hr) && result){(void)co_await release(result);result=0;}
        co_return hr;
    };
    const auto api_out=[&](std::string_view f,std::string_view symbol,std::vector<std::uint64_t> before,std::uint64_t& result)->Task{
        result=0;
        if(const auto error=code_of([&]{ensure();put_pointer(slot(at_out),0);}))co_return std::uint64_t{error};
        before.push_back(slot(at_out));
        const auto hr=co_await api_hr(f,symbol,std::move(before));
        if(const auto error=code_of([&]{result=get_pointer(slot(at_out));}))co_return std::uint64_t{error};
        if(failed(hr) && result){(void)co_await release(result);result=0;}
        co_return hr;
    };
    const auto query=[&](std::uint64_t object,const Guid& iid,std::uint64_t& result)->Task{
        result=0;
        if(!object)co_return std::uint64_t{e_pointer};
        if(const auto error=code_of([&]{ensure();m.write(GuestAddress{slot(at_guid)},iid);}))co_return std::uint64_t{error};
        co_return co_await get_out(object,0,{slot(at_guid)},result);
    };
    // MFGetService(object, service, iid)
    const auto get_service=[&](std::uint64_t object,const Guid& sid,const Guid& iid,std::uint64_t& result)->Task{
        result=0;
        if(!object)co_return std::uint64_t{mf_e_invalidrequest};
        if(const auto error=code_of([&]{ensure();m.write(GuestAddress{slot(at_guid)},sid);m.write(GuestAddress{slot(at_guid2)},iid);}))co_return std::uint64_t{error};
        co_return co_await api_out("mf.dll","MFGetService",{object,slot(at_guid),slot(at_guid2)},result);
    };
    const auto read_u32=[&](std::uint64_t at,std::uint32_t& v){return code_of([&]{v=load32(at);});};

    // ---- 物件生命週期 ----
    std::function<Task(std::uint64_t)> drop,shutdown_player;
    drop=[&](std::uint64_t block)->Task{
        if(!block)co_return std::uint64_t{0};
        auto it=s.objects.find(block);
        if(it==s.objects.end())co_return std::uint64_t{0};
        if(it->second.refs>1){--it->second.refs;co_return std::uint64_t{0};}
        it->second.refs=0;
        const auto kind=it->second.kind;
        if(kind==Kind::Player){
            if(!it->second.player.shutdown)(void)co_await shutdown_player(block);
        }else if(kind==Kind::Item){
            auto item=std::move(it->second.item);it->second.item=Item{};
            (void)co_await release(item.object);
            for(const auto& [index,sink]:item.sinks)(void)co_await release(sink);
            (void)co_await release(item.pd);
            if(item.source){if(item.owns_source)(void)co_await com(item.source,12,{});(void)co_await release(item.source);}
        }
        it=s.objects.find(block);
        if(it!=s.objects.end() && it->second.refs==0){s.objects.erase(it);(void)free_heap(m,block,gs);}
        co_return std::uint64_t{0};
    };
    shutdown_player=[&](std::uint64_t block)->Task{
        auto* o=find(block,Kind::Player);
        if(!o || o->player.shutdown)co_return std::uint64_t{0};
        auto& p=o->player;
        p.shutdown=true;p.state=state_shutdown;
        const auto session=std::exchange(p.session,0),events=std::exchange(p.events,0),notify=std::exchange(p.notify,0);
        const auto callback=std::exchange(p.callback,0),window=std::exchange(p.window,0);
        const auto item=std::exchange(p.item,0),setting=std::exchange(p.setting,0);
        auto effects=std::move(p.effects);p.effects.clear();
        auto queue=std::move(p.queue);p.queue.clear();p.ops.clear();
        if(window)s.windows.erase(window);
        if(session){(void)co_await com(session,13,{});(void)co_await release(session);}
        (void)co_await drop(events);(void)co_await drop(notify);
        (void)co_await drop(item);(void)co_await drop(setting);
        for(const auto& e:effects)(void)co_await release(e.object);
        for(const auto& e:queue){(void)co_await drop(e.item);(void)co_await release(e.mf_event);}
        (void)co_await release(callback);
        if(window){
            // 視窗只能由所屬執行緒銷毀；其他執行緒改送 WM_CLOSE。
            const auto owner_thread=co_await api("user32.dll","GetWindowThreadProcessId",{window,0});
            const auto current=co_await api("kernel32.dll","GetCurrentThreadId",{});
            if((owner_thread&0xffffffffULL)==(current&0xffffffffULL))(void)co_await api("user32.dll","DestroyWindow",{window});
            else (void)co_await api("user32.dll","PostMessageW",{window,0x10,0,0});
        }
        (void)co_await api("mfplat.dll","MFShutdown",{});
        co_return std::uint64_t{0};
    };

    // ---- 事件佇列與遞送 ----
    const auto enqueue=[&](std::uint64_t owner,Pending e)->bool{
        auto* o=find(owner,Kind::Player);
        if(!o || o->player.shutdown || !o->player.callback || o->player.queue.size()>=65536)return false;
        if(e.item)hold(e.item);
        e.state=o->player.state;o->player.queue.push_back(e);return true;
    };
    const auto post=[&](std::uint64_t owner,std::uint32_t type,std::uint64_t hr,std::uint64_t item){
        Pending e;e.type=type;e.hr=static_cast<std::uint32_t>(hr);e.item=item;(void)enqueue(owner,e);
    };
    const auto deliver=[&](std::uint64_t owner)->Task{
        auto* o=find(owner,Kind::Player);
        if(!o || o->player.delivering)co_return std::uint64_t{0};
        o->player.delivering=true;++o->refs;
        const unsigned header=x86_?20U:32U;
        for(;;){
            o=find(owner,Kind::Player);
            if(!o || o->player.queue.empty())break;
            const auto e=o->player.queue.front();o->player.queue.pop_front();
            const auto callback=o->player.shutdown?0:o->player.callback;
            if(callback){
                (void)co_await com(callback,1,{});
                std::uint64_t event=0;
                const auto error=code_of([&]{
                    event=allocate_heap(m,64);need(event!=0,e_outofmemory);m.fill(GuestAddress{event},0,64);
                    store32(event,e.type);store32(event+4,e.hr);put_pointer(event+8,owner);store32(event+8+unit,e.state);
                    switch(e.type){
                    case ev_mf:store32(event+header,e.mf_type);put_pointer(event+header+unit,e.mf_event);put_pointer(event+header+2*unit,e.item);break;
                    case ev_error:break;
                    case ev_rate_set:put_pointer(event+header,e.item);store32(event+header+unit,std::bit_cast<std::uint32_t>(e.rate));break;
                    case ev_item_created:put_pointer(event+header,e.item);put_pointer(event+header+unit,e.user_data);break;
                    default:put_pointer(event+header,e.item);break;
                    }
                });
                if(!error)(void)co_await com(callback,3,{event});
                if(event)(void)free_heap(m,event,gs);
                (void)co_await release(callback);
            }
            (void)co_await drop(e.item);(void)co_await release(e.mf_event);
        }
        if(auto* x=find(owner,Kind::Player))x->player.delivering=false;
        (void)co_await drop(owner);
        co_return std::uint64_t{0};
    };
    // 喚醒遞送：視窗訊息（建立執行緒）或工作佇列（FREE_THREADED）。
    const auto wake=[&](std::uint64_t owner)->Task{
        auto* o=find(owner,Kind::Player);
        if(!o || o->player.shutdown || o->player.queue.empty())co_return std::uint64_t{0};
        auto& p=o->player;
        if(p.options&1U){
            if(p.wake_pending || !p.notify)co_return std::uint64_t{0};
            p.wake_pending=true;const auto notify=p.notify;
            const auto hr=co_await api_hr("mfplat.dll","MFPutWorkItem",{1,notify,0});
            if(failed(hr))if(auto* x=find(owner,Kind::Player))x->player.wake_pending=false;
        }else{
            if(p.posted || !p.window)co_return std::uint64_t{0};
            p.posted=true;const auto window=p.window;
            const auto posted=co_await api("user32.dll","PostMessageW",{window,wm_mfplay_events,0,0});
            if(!(posted&0xffffffffULL))if(auto* x=find(owner,Kind::Player))x->player.posted=false;
        }
        co_return std::uint64_t{0};
    };

    // ---- 工作階段操作 ----
    const auto start_session=[&](std::uint64_t session,std::optional<std::int64_t> position)->Task{
        if(const auto error=code_of([&]{ensure();m.fill(GuestAddress{slot(at_guid)},0,16);if(position)write_i8(slot(at_pv),*position);else write_empty(slot(at_pv));}))co_return std::uint64_t{error};
        co_return co_await com(session,9,{slot(at_guid),slot(at_pv)});
    };
    const auto clock_time=[&](std::uint64_t session,std::int64_t& value)->Task{
        value=0;
        std::uint64_t clock=0,presentation=0;
        auto hr=co_await get_out(session,14,{},clock);
        if(!failed(hr)){hr=co_await query(clock,mf::iid_PresentationClock,presentation);(void)co_await release(clock);}
        if(!failed(hr)){
            if(const auto error=code_of([&]{store64(slot(at_time),0);}))hr=error;
            else hr=co_await com(presentation,10,{slot(at_time)});
            if(!failed(hr))if(const auto error=code_of([&]{value=static_cast<std::int64_t>(load64(slot(at_time)));}))hr=error;
        }
        (void)co_await release(presentation);
        co_return hr;
    };
    // 長度：MF_PD_DURATION 不存在時 found=false（回 S_OK、VT_EMPTY）。
    const auto pd_duration=[&](std::uint64_t pd,std::int64_t& value,bool& found)->Task{
        value=0;found=false;
        if(const auto error=code_of([&]{ensure();m.write(GuestAddress{slot(at_guid)},mf::MF_PD_DURATION);store64(slot(at_time),0);}))co_return std::uint64_t{error};
        const auto hr=co_await com(pd,8,{slot(at_guid),slot(at_time)});
        if(hr==mf_e_attribute_not_found)co_return std::uint64_t{0};
        if(!failed(hr))if(const auto error=code_of([&]{value=static_cast<std::int64_t>(load64(slot(at_time)));found=true;}))co_return std::uint64_t{error};
        co_return hr;
    };
    // 串流 i：是否選取與主類型。
    const auto stream_info=[&](std::uint64_t pd,std::uint32_t index,bool& selected,Guid& major)->Task{
        selected=false;major={};
        if(const auto error=code_of([&]{ensure();store32(slot(at_bool),0);put_pointer(slot(at_out),0);}))co_return std::uint64_t{error};
        auto hr=co_await com(pd,34,{index,slot(at_bool),slot(at_out)});
        std::uint64_t sd=0;std::uint32_t chosen=0;
        if(const auto error=code_of([&]{sd=get_pointer(slot(at_out));chosen=load32(slot(at_bool));}))co_return std::uint64_t{error};
        if(failed(hr)){(void)co_await release(sd);co_return hr;}
        selected=chosen!=0;
        std::uint64_t handler=0;
        hr=co_await get_out(sd,34,{},handler);
        if(!failed(hr)){
            if(const auto error=code_of([&]{m.fill(GuestAddress{slot(at_guid)},0,16);}))hr=error;
            else hr=co_await com(handler,8,{slot(at_guid)});
            if(!failed(hr))if(const auto error=code_of([&]{m.read(GuestAddress{slot(at_guid)},major);}))hr=error;
        }
        (void)co_await release(handler);(void)co_await release(sd);
        co_return hr;
    };
    const auto stream_count=[&](std::uint64_t pd,std::uint32_t& count)->Task{
        count=0;
        if(const auto error=code_of([&]{ensure();store32(slot(at_u32),0);}))co_return std::uint64_t{error};
        const auto hr=co_await com(pd,33,{slot(at_u32)});
        if(!failed(hr))if(const auto error=read_u32(slot(at_u32),count))co_return std::uint64_t{error};
        co_return hr;
    };
    const auto set_key=[&](const Guid& key){return code_of([&]{ensure();m.write(GuestAddress{slot(at_guid)},key);});};
    const auto set_unknown=[&](std::uint64_t node,const Guid& key,std::uint64_t value)->Task{
        if(const auto error=set_key(key))co_return std::uint64_t{error};
        co_return co_await com(node,27,{slot(at_guid),value});
    };
    const auto set_u32=[&](std::uint64_t node,const Guid& key,std::uint32_t value)->Task{
        if(const auto error=set_key(key))co_return std::uint64_t{error};
        co_return co_await com(node,21,{slot(at_guid),value});
    };
    const auto set_u64=[&](std::uint64_t node,const Guid& key,std::uint64_t value)->Task{
        if(const auto error=set_key(key))co_return std::uint64_t{error};
        co_return co_await com(node,22,{slot(at_guid),value},0,1U<<2);
    };
    // 效果的主類型：MFT 的輸入型別，或啟用物件的 MFT_INPUT_TYPES_Attributes。
    const auto effect_major=[&](std::uint64_t effect,Guid& major)->Task{
        major={};
        std::uint64_t mft=0,type=0;
        (void)co_await query(effect,mf::iid_Transform,mft);
        if(mft){
            auto hr=co_await get_out(mft,13,{0,0},type);
            if(failed(hr) || !type)hr=co_await get_out(mft,17,{0},type);
            (void)co_await release(mft);
            if(!type)co_return failed(hr)?hr:std::uint64_t{e_fail};
            if(const auto error=code_of([&]{m.write(GuestAddress{slot(at_guid)},mf::MF_MT_MAJOR_TYPE);m.fill(GuestAddress{slot(at_guid2)},0,16);}))hr=error;
            else hr=co_await com(type,10,{slot(at_guid),slot(at_guid2)});
            if(!failed(hr))if(const auto error=code_of([&]{m.read(GuestAddress{slot(at_guid2)},major);}))hr=error;
            (void)co_await release(type);
            co_return hr;
        }
        std::uint64_t activate=0;
        auto hr=co_await query(effect,mf::iid_Activate,activate);
        if(!activate)co_return failed(hr)?hr:std::uint64_t{e_fail};
        std::uint32_t size=0;
        if(const auto error=code_of([&]{m.write(GuestAddress{slot(at_guid)},mft_input_types);store32(slot(at_u32),0);}))hr=error;
        else hr=co_await com(activate,14,{slot(at_guid),slot(at_u32)});
        if(!failed(hr))if(const auto error=read_u32(slot(at_u32),size))hr=error;
        if(!failed(hr) && (size<32 || size>65536))hr=e_fail;
        std::uint64_t blob=0;
        if(!failed(hr)){blob=allocate_heap(m,size);if(!blob)hr=e_outofmemory;}
        if(!failed(hr))hr=co_await com(activate,15,{slot(at_guid),blob,size,slot(at_u32)});
        if(!failed(hr))if(const auto error=code_of([&]{m.read(GuestAddress{blob},major);}))hr=error;
        if(blob)(void)free_heap(m,blob,gs);
        (void)co_await release(activate);
        co_return hr;
    };
    // 依媒體項目的選取串流組拓撲：來源節點 →（效果）→ 輸出節點。
    const auto build=[&](std::uint64_t owner,std::uint64_t item_block,bool with_optional,std::uint64_t& topology_out,bool& used_optional)->Task{
        topology_out=0;used_optional=false;
        auto* o=find(owner,Kind::Player);auto* io=find(item_block,Kind::Item);
        if(!o || !io)co_return std::uint64_t{mf_e_shutdown};
        const auto pd=io->item.pd,source=io->item.source;const auto sinks=io->item.sinks;
        const bool has_start=io->item.has_start,has_stop=io->item.has_stop;const auto start=io->item.start,stop=io->item.stop;
        const auto hwnd=o->player.video_window;const auto effects=o->player.effects;
        std::vector<std::uint64_t> held;std::uint64_t topology=0;std::uint64_t hr=0;unsigned rendered=0;
        do{
            hr=co_await api_out("mf.dll","MFCreateTopology",{},topology);
            if(failed(hr))break;
            std::vector<std::optional<Guid>> majors(effects.size());
            for(std::size_t j=0;j<effects.size();++j){Guid g{};if(!failed(co_await effect_major(effects[j].object,g)))majors[j]=g;}
            for(std::size_t j=0;j<effects.size();++j)if(!majors[j] && !effects[j].optional){hr=mf_e_topo_unsupported;break;}
            if(failed(hr))break;
            std::uint32_t count=0;
            hr=co_await stream_count(pd,count);
            if(failed(hr))break;
            for(std::uint32_t i=0;i<count && i<256;++i){
                bool selected=false;Guid major{};
                hr=co_await stream_info(pd,i,selected,major);
                if(failed(hr))break;
                if(!selected)continue;
                std::uint64_t sink=0,sd=0;
                if(const auto f=sinks.find(i);f!=sinks.end())sink=f->second;
                else if(major==mf::MFMediaType_Audio){hr=co_await api_out("mf.dll","MFCreateAudioRendererActivate",{},sink);if(failed(hr))break;held.push_back(sink);}
                else if(major==mf::MFMediaType_Video && hwnd){hr=co_await api_out("mf.dll","MFCreateVideoRendererActivate",{hwnd},sink);if(failed(hr))break;held.push_back(sink);}
                else{(void)co_await com(pd,36,{i});continue;} // 沒有呈現方式的串流取消選取
                if(const auto error=code_of([&]{store32(slot(at_bool),0);put_pointer(slot(at_out),0);})){hr=error;break;}
                hr=co_await com(pd,34,{i,slot(at_bool),slot(at_out)});
                if(const auto error=code_of([&]{sd=get_pointer(slot(at_out));})){hr=error;break;}
                if(sd)held.push_back(sd);
                if(failed(hr))break;
                std::uint64_t node=0;
                hr=co_await api_out("mf.dll","MFCreateTopologyNode",{1},node);if(failed(hr))break;held.push_back(node);
                hr=co_await set_unknown(node,mf::MF_TOPONODE_SOURCE,source);if(failed(hr))break;
                hr=co_await set_unknown(node,mf::MF_TOPONODE_PRESENTATION_DESCRIPTOR,pd);if(failed(hr))break;
                hr=co_await set_unknown(node,mf::MF_TOPONODE_STREAM_DESCRIPTOR,sd);if(failed(hr))break;
                if(has_start){hr=co_await set_u64(node,mf::MF_TOPONODE_MEDIASTART,static_cast<std::uint64_t>(start));if(failed(hr))break;}
                if(has_stop){hr=co_await set_u64(node,mf::MF_TOPONODE_MEDIASTOP,static_cast<std::uint64_t>(stop));if(failed(hr))break;}
                hr=co_await com(topology,34,{node});if(failed(hr))break;
                auto previous=node;
                for(std::size_t j=0;j<effects.size() && !failed(hr);++j){
                    if(!majors[j] || *majors[j]!=major || (effects[j].optional && !with_optional))continue;
                    if(effects[j].optional)used_optional=true;
                    std::uint64_t transform=0;
                    hr=co_await api_out("mf.dll","MFCreateTopologyNode",{2},transform);if(failed(hr))break;held.push_back(transform);
                    hr=co_await com(transform,33,{effects[j].object});if(failed(hr))break;
                    hr=co_await com(topology,34,{transform});if(failed(hr))break;
                    hr=co_await com(previous,40,{0,transform,0});if(failed(hr))break;
                    previous=transform;
                }
                if(failed(hr))break;
                std::uint64_t output=0;
                hr=co_await api_out("mf.dll","MFCreateTopologyNode",{0},output);if(failed(hr))break;held.push_back(output);
                hr=co_await com(output,33,{sink});if(failed(hr))break;
                hr=co_await set_u32(output,mf::MF_TOPONODE_STREAMID,0);if(failed(hr))break;
                hr=co_await set_u32(output,mf::MF_TOPONODE_NOSHUTDOWN_ON_REMOVE,0);if(failed(hr))break;
                hr=co_await com(topology,34,{output});if(failed(hr))break;
                hr=co_await com(previous,40,{0,output,0});if(failed(hr))break;
                ++rendered;
            }
        }while(false);
        for(const auto p:held)(void)co_await release(p);
        if(!failed(hr) && !rendered)hr=mf_e_topo_unsupported;
        if(failed(hr)){(void)co_await release(topology);co_return hr;}
        topology_out=topology;
        co_return std::uint64_t{0};
    };
    const auto set_topology=[&](std::uint64_t owner,std::uint64_t item_block,bool with_optional)->Task{
        std::uint64_t topology=0;bool used=false;
        auto hr=co_await build(owner,item_block,with_optional,topology,used);
        auto* o=find(owner,Kind::Player);
        if(!failed(hr) && (!o || o->player.shutdown))hr=mf_e_shutdown;
        if(!failed(hr)){o->player.had_optional=used;const auto session=o->player.session;hr=co_await com(session,7,{1,topology});}
        (void)co_await release(topology);
        co_return hr;
    };
    const auto set_media_item=[&](std::uint64_t owner,std::uint64_t item_block)->Task{
        auto* o=find(owner,Kind::Player);
        if(!o || o->player.shutdown)co_return std::uint64_t{mf_e_shutdown};
        if(o->player.setting || o->player.clearing)co_return std::uint64_t{mf_e_invalidrequest};
        auto* io=find(item_block,Kind::Item);
        if(!io || io->item.player!=owner || io->item.player_serial!=o->serial)co_return std::uint64_t{e_invalidarg};
        hold(item_block);o->player.setting=item_block;o->player.retry_optional=true;
        const auto hr=co_await set_topology(owner,item_block,true);
        if(failed(hr)){
            o=find(owner,Kind::Player);
            if(o && o->player.setting==item_block){o->player.setting=0;o->player.auto_play=false;(void)co_await drop(item_block);}
            co_return hr;
        }
        co_return std::uint64_t{0};
    };
    const auto play=[&](std::uint64_t owner)->Task{
        auto* o=find(owner,Kind::Player);
        if(!o || o->player.shutdown)co_return std::uint64_t{mf_e_shutdown};
        auto& p=o->player;
        if(!p.item || p.clearing)co_return std::uint64_t{mf_e_invalidrequest};
        std::optional<std::int64_t> position;
        if(p.state==state_stopped){
            if(p.seek)position=p.seek;
            else if(const auto* io=find(p.item,Kind::Item);io && io->item.has_start)position=io->item.start;
        }
        const auto session=p.session;p.ops.push_back(Op::Play);
        const auto hr=co_await start_session(session,position);
        if(auto* x=find(owner,Kind::Player)){
            if(failed(hr)){if(!x->player.ops.empty())x->player.ops.pop_back();}
            else if(position)x->player.seek.reset();
        }
        co_return hr;
    };
    // 視訊顯示控制（MR_VIDEO_RENDER_SERVICE）。
    const auto display=[&](std::uint64_t owner,std::uint64_t& result)->Task{
        result=0;
        auto* o=find(owner,Kind::Player);
        if(!o || o->player.shutdown)co_return std::uint64_t{mf_e_shutdown};
        if(!o->player.item || !o->player.video_window)co_return std::uint64_t{mf_e_invalidrequest};
        const auto hr=co_await get_service(o->player.session,mf::MR_VIDEO_RENDER_SERVICE,iid_display_control,result);
        co_return failed(hr) || !result?std::uint64_t{mf_e_invalidrequest}:std::uint64_t{0};
    };
    // 保存的音量／平衡／靜音套用到工作階段（沒有音訊串流時沒有服務，略過）。
    const auto apply_audio=[&](std::uint64_t owner)->Task{
        auto* o=find(owner,Kind::Player);
        if(!o || o->player.shutdown || !o->player.item)co_return std::uint64_t{0};
        const auto session=o->player.session;const auto volume=o->player.volume,balance=o->player.balance;const bool mute=o->player.mute;
        std::uint64_t simple=0;
        if(!failed(co_await get_service(session,mf::MR_POLICY_VOLUME_SERVICE,mf::iid_SimpleVolume,simple)) && simple){
            (void)co_await com(simple,3,{fbits(volume)},1U<<1);
            (void)co_await com(simple,5,{mute?1U:0U});
        }
        (void)co_await release(simple);
        std::uint64_t channels=0;
        if(!failed(co_await get_service(session,mf::MR_STREAM_VOLUME_SERVICE,mf::iid_StreamVolume,channels)) && channels){
            std::uint32_t n=0;
            if(!code_of([&]{store32(slot(at_u32),0);}) && !failed(co_await com(channels,3,{slot(at_u32)})) && !read_u32(slot(at_u32),n) && n>=2 && n<=4){
                const float left=balance>0?1-balance:1,right=balance<0?1+balance:1;
                if(!code_of([&]{for(std::uint32_t c=0;c<n;++c)store32(slot(at_floats)+c*4,std::bit_cast<std::uint32_t>(c==0?left:c==1?right:1.0f));}))
                    (void)co_await com(channels,6,{n,slot(at_floats)});
            }
        }
        (void)co_await release(channels);
        co_return std::uint64_t{0};
    };
    const auto apply_video=[&](std::uint64_t owner)->Task{
        std::uint64_t control=0;
        if(failed(co_await display(owner,control)))co_return std::uint64_t{0};
        if(auto* o=find(owner,Kind::Player)){
            const auto source=o->player.source;const auto aspect=o->player.aspect,border=o->player.border;
            if(!code_of([&]{for(unsigned c=0;c<4;++c)store32(slot(at_rect)+c*4,std::bit_cast<std::uint32_t>(source[c]));}))
                (void)co_await com(control,5,{slot(at_rect),0});
            (void)co_await com(control,7,{aspect});
            (void)co_await com(control,13,{border});
        }
        (void)co_await release(control);
        co_return std::uint64_t{0};
    };

    // ---- 工作階段事件 ----
    const auto pop_op=[&](std::uint64_t owner,std::initializer_list<Op> kinds,Op fallback){
        auto* o=find(owner,Kind::Player);if(!o)return fallback;
        auto& q=o->player.ops;
        if(!q.empty() && std::find(kinds.begin(),kinds.end(),q.front())!=kinds.end()){const auto v=q.front();q.pop_front();return v;}
        return fallback;
    };
    const auto set_state=[&](std::uint64_t owner,std::uint32_t value){if(auto* o=find(owner,Kind::Player);o && !o->player.shutdown)o->player.state=value;};
    const auto current_item=[&](std::uint64_t owner){auto* o=find(owner,Kind::Player);return o?o->player.item:0;};
    // 回傳真表示事件物件的參考已交給佇列。
    const auto handle=[&](std::uint64_t owner,std::uint32_t type,std::uint32_t status,std::uint64_t event)->service_callback::Task<bool>{
        auto* o=find(owner,Kind::Player);
        if(!o || o->player.shutdown)co_return false;
        const auto session=o->player.session;
        switch(type){
        case me_started:{
            const auto op=pop_op(owner,{Op::Play,Op::Seek,Op::SeekPause,Op::Step},Op::Play);
            const auto item=current_item(owner);
            const auto kind=op==Op::Seek || op==Op::SeekPause?ev_position_set:op==Op::Step?ev_frame_step:ev_play;
            if(failed(status)){post(owner,kind,status,item);break;}
            set_state(owner,state_playing);
            if(op==Op::SeekPause || op==Op::Step){
                // 暫停中定位與逐格：開始後立刻暫停，事件在暫停完成時送出。
                if(auto* x=find(owner,Kind::Player))x->player.ops.push_back(op==Op::Step?Op::PauseStep:Op::PauseSeek);
                const auto hr=co_await com(session,10,{});
                if(failed(hr)){if(auto* x=find(owner,Kind::Player);x && !x->player.ops.empty())x->player.ops.pop_back();post(owner,kind,hr,item);}
            }else post(owner,kind,0,item);
            break;
        }
        case me_paused:{
            const auto op=pop_op(owner,{Op::Pause,Op::PauseSeek,Op::PauseStep},Op::Pause);
            if(!failed(status))set_state(owner,state_paused);
            post(owner,op==Op::PauseSeek?ev_position_set:op==Op::PauseStep?ev_frame_step:ev_pause,status,current_item(owner));
            break;
        }
        case me_stopped:
            (void)pop_op(owner,{Op::Stop},Op::Stop);
            if(!failed(status))set_state(owner,state_stopped);
            post(owner,ev_stop,status,current_item(owner));
            break;
        case me_ended:
            if(!failed(status))set_state(owner,state_stopped);
            post(owner,ev_playback_ended,status,current_item(owner));
            break;
        case me_rate_changed:{
            float rate=o->player.rate;
            if(!code_of([&]{write_empty(slot(at_pv));}) && !failed(co_await com(event,36,{slot(at_pv)})))
                (void)code_of([&]{if(m.load(GuestAddress{slot(at_pv)},16)==4)rate=std::bit_cast<float>(load32(slot(at_pv)+8));});
            if(auto* x=find(owner,Kind::Player);x && !failed(status))x->player.rate=rate;
            Pending e;e.type=ev_rate_set;e.hr=status;e.item=current_item(owner);e.rate=rate;(void)enqueue(owner,e);
            break;
        }
        case me_topology_set:{
            if(o->player.clearing){
                // ClearMediaItem：SetTopology(CLEAR_CURRENT, NULL) 完成。
                o->player.clearing=false;
                const auto old=std::exchange(o->player.item,0);
                if(!failed(status)){o->player.state=state_empty;o->player.ops.clear();o->player.seek.reset();}
                else o->player.item=old;
                post(owner,ev_item_cleared,status,old);
                if(!failed(status))(void)co_await drop(old);
                break;
            }
            if(!failed(status) || !o->player.setting)break;
            const auto item=o->player.setting;
            if(o->player.retry_optional && o->player.had_optional){
                o->player.retry_optional=false;
                if(!failed(co_await set_topology(owner,item,false)))break;
            }
            if(auto* x=find(owner,Kind::Player);x && x->player.setting==item){
                x->player.setting=0;x->player.auto_play=false;
                post(owner,ev_item_set,status,item);
                (void)co_await drop(item);
            }
            break;
        }
        case me_topology_status:{
            std::uint32_t value=0;
            if(code_of([&]{m.write(GuestAddress{slot(at_guid)},mf::MF_EVENT_TOPOLOGY_STATUS);store32(slot(at_u32),0);}) ||
               failed(co_await com(event,7,{slot(at_guid),slot(at_u32)})) || read_u32(slot(at_u32),value) || value!=100)break;
            auto* x=find(owner,Kind::Player);
            if(!x || x->player.shutdown || !x->player.setting)break;
            auto& p=x->player;
            const auto item=std::exchange(p.setting,0);const auto old=std::exchange(p.item,item);
            p.state=state_stopped;p.seek.reset();p.ops.clear();
            const bool autoplay=std::exchange(p.auto_play,false);
            post(owner,ev_item_set,0,item);
            if(old)(void)co_await drop(old); // 同一項目重設時抵銷 set_media_item 多加的參考
            (void)co_await apply_audio(owner);
            (void)co_await apply_video(owner);
            if(autoplay){const auto hr=co_await play(owner);if(failed(hr))post(owner,ev_play,hr,item);}
            break;
        }
        case me_error:post(owner,ev_error,failed(status)?status:e_fail,0);break;
        case me_closed:break;
        default:{
            // 其他工作階段事件以 MFP_EVENT_TYPE_MF 轉送。
            Pending e;e.type=ev_mf;e.hr=status;e.mf_type=type;e.mf_event=event;e.item=current_item(owner);
            co_return enqueue(owner,e);
        }
        }
        co_return false;
    };
    // 開啟媒體項目：URL 經來源解析器；物件為 IMFMediaSource 直接使用，IMFByteStream 經來源解析器。
    const auto open_item=[&](std::uint64_t owner,std::uint64_t url,std::uint64_t object,std::uint64_t user,std::uint64_t& result)->Task{
        result=0;
        std::u16string text;
        if(url)if(const auto error=code_of([&]{text=read_utf16(m,GuestAddress{url},32767);}))co_return std::uint64_t{error};
        if(const auto error=code_of(ensure))co_return std::uint64_t{error};
        std::uint64_t source=0,hr=0;
        if(object)(void)co_await query(object,iid_media_source,source);
        const bool owns=!source;
        if(!source){
            std::uint64_t resolver=0,unknown=0,stream=0;
            hr=co_await api_out("mfplat.dll","MFCreateSourceResolver",{},resolver);
            if(!failed(hr)){
                if(const auto error=code_of([&]{store32(slot(at_u32),0);put_pointer(slot(at_out),0);}))hr=error;
                else if(url)hr=co_await com(resolver,3,{url,1,0,slot(at_u32),slot(at_out)});
                else{
                    hr=co_await query(object,iid_byte_stream,stream);
                    if(!failed(hr) && stream){
                        if(const auto reset=code_of([&]{put_pointer(slot(at_out),0);}))hr=reset;
                        else hr=co_await com(resolver,4,{stream,0,1,0,slot(at_u32),slot(at_out)});
                    }else hr=e_invalidarg;
                }
                if(const auto error=code_of([&]{unknown=get_pointer(slot(at_out));});error && !failed(hr))hr=error;
                if(!failed(hr) && unknown)hr=co_await query(unknown,iid_media_source,source);
                else if(!failed(hr))hr=e_nointerface;
            }
            (void)co_await release(unknown);(void)co_await release(stream);(void)co_await release(resolver);
        }
        if(failed(hr) || !source){(void)co_await release(source);co_return failed(hr)?hr:std::uint64_t{e_invalidarg};}
        std::uint64_t pd=0;
        hr=co_await get_out(source,8,{},pd);
        if(failed(hr)){(void)co_await release(pd);if(owns)(void)co_await com(source,12,{});(void)co_await release(source);co_return hr;}
        if(object)(void)co_await com(object,1,{});
        auto* o=find(owner,Kind::Player);
        std::uint64_t block=0;
        const auto error=o?code_of([&]{
            Object item;item.kind=Kind::Item;item.item.player=owner;item.item.player_serial=o->serial;
            item.item.object=object;item.item.source=source;item.item.pd=pd;item.item.user_data=user;
            item.item.has_url=url!=0;item.item.url=std::move(text);item.item.owns_source=owns;
            block=create(std::move(item));
        }):mf_e_shutdown;
        if(error){
            (void)co_await release(object);(void)co_await release(pd);if(owns)(void)co_await com(source,12,{});(void)co_await release(source);
            co_return std::uint64_t{error};
        }
        result=block;
        co_return std::uint64_t{0};
    };
    const auto create_window=[&](std::uint64_t& window)->Task{
        window=0;
        GuestScratch g(*this,m,gs);
        const auto class_name=g.text(window_class);
        if(!class_name)co_return std::uint64_t{e_outofmemory};
        const auto module=g.text(u"mfplay.dll");
        auto instance=module?co_await api("kernel32.dll","GetModuleHandleW",{module}):0;
        if(!(instance&mask))instance=runtime_.image.base;
        if(!gui_class_record(window_class,false)){
            const GuiClassAbi abi(x86_,false);
            const auto record=g.allocate(abi.size);
            if(!record)co_return std::uint64_t{e_outofmemory};
            m.fill(GuestAddress{record},0,abi.size);
            m.store(GuestAddress{record+abi.procedure},abi.pointer_bits,resolve("internal-mfplay-window","WindowProc").value);
            m.store(GuestAddress{record+abi.instance},abi.pointer_bits,instance&mask);
            m.store(GuestAddress{record+abi.name},abi.pointer_bits,class_name);
            if(!(co_await api("user32.dll","RegisterClassW",{record})&0xffffU) && !gui_class_record(window_class,false))co_return std::uint64_t{e_fail};
        }
        // HWND_MESSAGE
        window=(co_await api("user32.dll","CreateWindowExW",{0,class_name,0,0,0,0,0,0,(~std::uint64_t{2})&mask,0,instance&mask,0}))&mask;
        co_return window?std::uint64_t{0}:std::uint64_t{e_fail};
    };

    std::uint64_t result=0;
    try{
        if(family=="internal-mfplay-window"){
            const auto window=arg(0);const auto message=u32(1);
            if(message==wm_mfplay_events){
                const auto found=s.windows.find(window);
                if(found!=s.windows.end()){
                    const auto owner=found->second;
                    if(auto* o=find(owner,Kind::Player))o->player.posted=false;
                    (void)co_await deliver(owner);
                }
                result=0;
            }else{
                if(message==2)s.windows.erase(window); // WM_DESTROY
                result=co_await api("user32.dll","DefWindowProcW",{window,message,arg(2),arg(3)});
            }
        }else if(name=="MFPCreateMediaPlayer"){
            out(arg(5));
            const auto options=u32(2);need(!(options&~7U),e_invalidarg);
            auto hr=co_await api_hr("mfplat.dll","MFStartup",{0x00020070,0});
            if(failed(hr))fail(static_cast<std::uint32_t>(hr));
            if(arg(3))(void)co_await com(arg(3),1,{});
            Object player;player.kind=Kind::Player;player.player.options=options;player.player.callback=arg(3);player.player.video_window=arg(4);
            std::uint64_t block=0;
            if(const auto error=code_of([&]{block=create(std::move(player));})){
                if(arg(3))(void)co_await release(arg(3));
                (void)co_await api("mfplat.dll","MFShutdown",{});fail(error);
            }
            // 之後的失敗一律經 drop 收尾（Shutdown 放開回呼、工作階段並呼叫 MFShutdown）。
            hr=0;
            if(const auto error=code_of([&]{
                const auto serial=find(block,Kind::Player)->serial;
                Object events;events.kind=Kind::Callback;events.owner=block;events.owner_serial=serial;
                const auto e=create(std::move(events));
                Object notify;notify.kind=Kind::Callback;notify.owner=block;notify.owner_serial=serial;notify.notify=true;
                const auto n=create(std::move(notify));
                auto* o=find(block,Kind::Player);o->player.events=e;o->player.notify=n;
            }))hr=error;
            if(!failed(hr) && !(options&1U) && arg(3)){
                std::uint64_t window=0;hr=co_await create_window(window);
                if(!failed(hr)){if(auto* o=find(block,Kind::Player)){o->player.window=window;s.windows[window]=block;}}
            }
            std::uint64_t session=0;
            if(!failed(hr))hr=co_await api_out("mf.dll","MFCreateMediaSession",{0},session);
            if(!failed(hr)){
                auto* o=find(block,Kind::Player);o->player.session=session;
                hr=co_await com(session,4,{o->player.events,0});
            }
            if(!failed(hr) && arg(0)){
                std::uint64_t item=0;
                hr=co_await open_item(block,arg(0),0,0,item);
                if(!failed(hr)){
                    // 先設旗標：拓撲可能在 set_media_item 返回前就在工作佇列完成。
                    if(u32(1))if(auto* o=find(block,Kind::Player))o->player.auto_play=true;
                    hr=co_await set_media_item(block,item);
                    (void)co_await drop(item);
                }
            }
            if(failed(hr)){(void)co_await drop(block);fail(static_cast<std::uint32_t>(hr));}
            put_pointer(arg(5),block);
            result=0;
        }else if(family=="internal-mfplay-callback"){
            const auto self=arg(0);
            if(name=="QueryInterface"){
                out(arg(2));const auto iid=read_guid(arg(1));
                need(iid==mf::unknown || iid==iid_async_callback,e_nointerface);
                need(find(self,Kind::Callback)!=nullptr,e_pointer);hold(self);put_pointer(arg(2),self);
            }else if(name=="AddRef"){auto* o=find(self,Kind::Callback);need(o!=nullptr,e_pointer);result=++o->refs;}
            else if(name=="Release"){
                auto* o=find(self,Kind::Callback);need(o!=nullptr,e_pointer);
                result=o->refs>1?o->refs-1:0;(void)co_await drop(self);
            }else if(name=="GetParameters")result=e_notimpl;
            else if(name=="Invoke"){
                auto* cb=find(self,Kind::Callback);
                if(cb){const auto* owner=find(cb->owner,Kind::Player);if(!owner || owner->serial!=cb->owner_serial)cb=nullptr;}
                if(cb && cb->notify){
                    const auto owner=cb->owner;
                    if(auto* o=find(owner,Kind::Player))o->player.wake_pending=false;
                    (void)co_await deliver(owner);
                }else if(cb){
                    const auto owner=cb->owner;
                    auto* o=find(owner,Kind::Player);
                    if(o && !o->player.shutdown && o->player.session){
                        const auto session=o->player.session;
                        std::uint64_t event=0;
                        const auto hr=co_await get_out(session,5,{arg(1)},event);
                        if(!failed(hr) && event){
                            std::uint32_t type=0,status=0;
                            if(!code_of([&]{store32(slot(at_u32),0);}) && !failed(co_await com(event,33,{slot(at_u32)})))(void)read_u32(slot(at_u32),type);
                            if(!code_of([&]{store32(slot(at_u32),0);}) && !failed(co_await com(event,35,{slot(at_u32)})))(void)read_u32(slot(at_u32),status);
                            const bool kept=co_await handle(owner,type,status,event);
                            if(!kept)(void)co_await release(event);
                            if(type!=me_closed){
                                auto* x=find(owner,Kind::Player);
                                if(x && !x->player.shutdown && x->player.session==session)(void)co_await com(session,4,{self,0});
                            }
                            (void)co_await wake(owner);
                        }
                    }
                }
                result=0;
            }else result=e_notimpl;
        }else if(family=="internal-mfplay-item"){
            const auto self=arg(0);
            auto* io=find(self,Kind::Item);need(io!=nullptr,e_pointer);
            if(name=="QueryInterface"){
                out(arg(2));const auto iid=read_guid(arg(1));
                need(iid==mf::unknown || iid==iid_item,e_nointerface);hold(self);put_pointer(arg(2),self);
            }else if(name=="AddRef")result=++io->refs;
            else if(name=="Release"){result=io->refs>1?io->refs-1:0;(void)co_await drop(self);}
            else if(name=="GetMediaPlayer"){
                out(arg(1));
                auto* o=find(io->item.player,Kind::Player);
                need(o!=nullptr && o->serial==io->item.player_serial,mf_e_shutdown);
                ++o->refs;put_pointer(arg(1),io->item.player);
            }else if(name=="GetURL"){
                out(arg(1));need(io->item.has_url,mf_e_not_found);
                const auto bytes=utf16_bytes(io->item.url);
                const auto copy=co_await api("ole32.dll","CoTaskMemAlloc",{bytes.size()});
                need((copy&mask)!=0,e_outofmemory);
                m.write(GuestAddress{copy&mask},bytes);put_pointer(arg(1),copy&mask);
            }else if(name=="GetObject"){
                out(arg(1));const auto object=io->item.object;need(object!=0,mf_e_not_found);
                (void)co_await com(object,1,{});put_pointer(arg(1),object);
            }else if(name=="GetUserData"){need(arg(1)!=0,e_pointer);put_pointer(arg(1),io->item.user_data);}
            else if(name=="SetUserData")io->item.user_data=arg(1);
            else if(name=="GetStartStopPosition"){
                const auto& item=io->item;
                if(arg(1))m.fill(GuestAddress{arg(1)},0,16);
                if(arg(2)){if(item.has_start)write_i8(arg(2),item.start);else write_empty(arg(2));}
                if(arg(3))m.fill(GuestAddress{arg(3)},0,16);
                if(arg(4)){if(item.has_stop)write_i8(arg(4),item.stop);else write_empty(arg(4));}
            }else if(name=="SetStartStopPosition"){
                auto has_start=io->item.has_start,has_stop=io->item.has_stop;auto start=io->item.start,stop=io->item.stop;
                if(arg(1) && arg(2)){zero_guid(arg(1));const auto v=read_position(arg(2));has_start=v.has_value();start=v.value_or(0);}
                else need(!arg(1) && !arg(2),e_invalidarg);
                if(arg(3) && arg(4)){zero_guid(arg(3));const auto v=read_position(arg(4));has_stop=v.has_value();stop=v.value_or(0);}
                else need(!arg(3) && !arg(4),e_invalidarg);
                if(has_start && has_stop)need(stop>start,e_invalidarg);
                io->item.has_start=has_start;io->item.start=start;io->item.has_stop=has_stop;io->item.stop=stop;
            }else if(name=="HasVideo" || name=="HasAudio"){
                need(arg(1) || arg(2),e_pointer);
                const auto pd=io->item.pd;const auto wanted=name=="HasVideo"?mf::MFMediaType_Video:mf::MFMediaType_Audio;
                std::uint32_t count=0;auto hr=co_await stream_count(pd,count);
                bool has=false,selected_any=false;
                for(std::uint32_t i=0;i<count && i<256 && !failed(hr);++i){
                    bool selected=false;Guid major{};hr=co_await stream_info(pd,i,selected,major);
                    if(!failed(hr) && major==wanted){has=true;selected_any=selected_any || selected;}
                }
                if(failed(hr))fail(static_cast<std::uint32_t>(hr));
                if(arg(1))store32(arg(1),has?1U:0U);
                if(arg(2))store32(arg(2),selected_any?1U:0U);
            }else if(name=="IsProtected"){
                need(arg(1)!=0,e_pointer);
                const auto pd=io->item.pd;std::uint32_t count=0;auto hr=co_await stream_count(pd,count);bool protected_content=false;
                for(std::uint32_t i=0;i<count && i<256 && !failed(hr);++i){bool selected=false;Guid major{};hr=co_await stream_info(pd,i,selected,major);protected_content=protected_content || major==mf::MFMediaType_Protected;}
                if(failed(hr))fail(static_cast<std::uint32_t>(hr));
                store32(arg(1),protected_content?1U:0U);
            }else if(name=="GetDuration"){
                zero_guid(arg(1));need(arg(2)!=0,e_pointer);
                std::int64_t value=0;bool found=false;const auto hr=co_await pd_duration(io->item.pd,value,found);
                if(failed(hr))fail(static_cast<std::uint32_t>(hr));
                if(found)write_ui8(arg(2),static_cast<std::uint64_t>(value));else write_empty(arg(2));
            }else if(name=="GetNumberOfStreams"){
                need(arg(1)!=0,e_pointer);std::uint32_t count=0;const auto hr=co_await stream_count(io->item.pd,count);
                if(failed(hr))fail(static_cast<std::uint32_t>(hr));
                store32(arg(1),count);
            }else if(name=="GetStreamSelection"){
                need(arg(2)!=0,e_pointer);bool selected=false;Guid major{};
                const auto hr=co_await stream_info(io->item.pd,u32(1),selected,major);
                if(failed(hr))fail(static_cast<std::uint32_t>(hr));
                store32(arg(2),selected?1U:0U);
            }else if(name=="SetStreamSelection"){
                std::uint32_t count=0;auto hr=co_await stream_count(io->item.pd,count);
                if(!failed(hr) && u32(1)>=count)hr=mf_e_invalid_stream_number;
                if(!failed(hr)){if(auto* x=find(self,Kind::Item))hr=co_await com(x->item.pd,u32(2)?35U:36U,{u32(1)});}
                if(failed(hr))fail(static_cast<std::uint32_t>(hr));
            }else if(name=="GetStreamAttribute"){
                need(arg(2)!=0 && arg(3)!=0,e_pointer);
                const auto pd=io->item.pd;const auto key=read_guid(arg(2));
                ensure();
                store32(slot(at_bool),0);put_pointer(slot(at_out),0);
                auto hr=co_await com(pd,34,{u32(1),slot(at_bool),slot(at_out)});
                const auto sd=get_pointer(slot(at_out));
                if(!failed(hr)){
                    m.write(GuestAddress{slot(at_guid2)},key);
                    hr=co_await com(sd,3,{slot(at_guid2),arg(3)});
                    if(hr==mf_e_attribute_not_found){
                        // 串流描述沒有時查目前的媒體型別。
                        std::uint64_t handler=0,type=0;
                        hr=co_await get_out(sd,34,{},handler);
                        if(!failed(hr))hr=co_await get_out(handler,7,{},type);
                        if(!failed(hr))hr=co_await com(type,3,{slot(at_guid2),arg(3)});
                        (void)co_await release(type);(void)co_await release(handler);
                    }
                }
                (void)co_await release(sd);
                if(failed(hr))fail(static_cast<std::uint32_t>(hr));
            }else if(name=="GetPresentationAttribute"){
                need(arg(1)!=0 && arg(2)!=0,e_pointer);
                const auto hr=co_await com(io->item.pd,3,{arg(1),arg(2)});
                if(failed(hr))fail(static_cast<std::uint32_t>(hr));
            }else if(name=="GetCharacteristics"){
                need(arg(1)!=0,e_pointer);ensure();store32(slot(at_u32),0);
                const auto hr=co_await com(io->item.source,7,{slot(at_u32)});
                if(failed(hr))fail(static_cast<std::uint32_t>(hr));
                store32(arg(1),load32(slot(at_u32))&0xfU);
            }else if(name=="SetStreamSink"){
                const auto index=u32(1);
                std::uint32_t count=0;auto hr=co_await stream_count(io->item.pd,count);
                if(!failed(hr) && index>=count)hr=mf_e_invalid_stream_number;
                std::uint64_t sink=0;
                if(!failed(hr) && arg(2)){
                    hr=co_await query(arg(2),mf::iid_Activate,sink);
                    if(!sink)hr=co_await query(arg(2),iid_stream_sink,sink);
                    if(!sink)hr=e_invalidarg;
                }
                if(failed(hr)){(void)co_await release(sink);fail(static_cast<std::uint32_t>(hr));}
                std::uint64_t old=0;
                if(auto* x=find(self,Kind::Item)){
                    if(const auto f=x->item.sinks.find(index);f!=x->item.sinks.end()){old=f->second;x->item.sinks.erase(f);}
                    if(sink)x->item.sinks[index]=sink;
                }else old=sink;
                (void)co_await release(old);
            }else if(name=="GetMetadata"){
                out(arg(1));
                std::uint64_t store=0;
                const auto hr=co_await get_service(io->item.source,property_handler_service,iid_property_store,store);
                if(failed(hr) || !store)fail(failed(hr)?static_cast<std::uint32_t>(hr):mf_e_not_found);
                put_pointer(arg(1),store);
            }else result=e_notimpl;
        }else if(family=="internal-mfplay-player"){
            const auto self=arg(0);
            auto* o=find(self,Kind::Player);need(o!=nullptr,e_pointer);
            if(name=="QueryInterface"){
                out(arg(2));const auto iid=read_guid(arg(1));
                need(iid==mf::unknown || iid==iid_player,e_nointerface);hold(self);put_pointer(arg(2),self);
            }else if(name=="AddRef")result=++o->refs;
            else if(name=="Release"){result=o->refs>1?o->refs-1:0;(void)co_await drop(self);}
            else if(name=="GetState"){need(arg(1)!=0,e_pointer);store32(arg(1),o->player.state);}
            else if(name=="Shutdown"){(void)co_await shutdown_player(self);}
            else{
                need(!o->player.shutdown,mf_e_shutdown);
                auto& p=o->player;
                if(name=="Play"){const auto hr=co_await play(self);if(failed(hr))fail(static_cast<std::uint32_t>(hr));}
                else if(name=="Pause" || name=="Stop"){
                    need(p.item!=0 && !p.clearing,mf_e_invalidrequest);
                    const bool pause=name=="Pause";
                    p.ops.push_back(pause?Op::Pause:Op::Stop);if(!pause)p.seek.reset();
                    const auto session=p.session;
                    const auto hr=co_await com(session,pause?10U:11U,{});
                    if(failed(hr)){if(auto* x=find(self,Kind::Player);x && !x->player.ops.empty())x->player.ops.pop_back();fail(static_cast<std::uint32_t>(hr));}
                }else if(name=="FrameStep"){
                    need(p.item!=0 && !p.clearing && (p.state==state_paused || p.state==state_stopped),mf_e_invalidrequest);
                    const auto session=p.session;const auto item=p.item;const auto state=p.state;
                    std::optional<std::int64_t> seek=p.seek;
                    // 目前位置＋一個畫面時間（視訊串流的 MF_MT_FRAME_RATE；沒有時 1/30 秒）。
                    std::int64_t position=0;
                    if(state==state_paused){const auto hr=co_await clock_time(session,position);if(failed(hr))fail(static_cast<std::uint32_t>(hr));}
                    else if(seek)position=*seek;
                    else if(const auto* io=find(item,Kind::Item);io && io->item.has_start)position=io->item.start;
                    std::int64_t frame=333333;bool video=false;
                    if(auto* io=find(item,Kind::Item)){
                        const auto pd=io->item.pd;std::uint32_t count=0;auto hr=co_await stream_count(pd,count);
                        for(std::uint32_t i=0;i<count && i<256 && !failed(hr) && !video;++i){
                            bool selected=false;Guid major{};hr=co_await stream_info(pd,i,selected,major);
                            if(failed(hr) || !selected || major!=mf::MFMediaType_Video)continue;
                            video=true;
                            store32(slot(at_bool),0);put_pointer(slot(at_out),0);
                            if(failed(co_await com(pd,34,{i,slot(at_bool),slot(at_out)})))continue;
                            const auto sd=get_pointer(slot(at_out));std::uint64_t handler=0,type=0;
                            if(!failed(co_await get_out(sd,34,{},handler)) && !failed(co_await get_out(handler,7,{},type))){
                                m.write(GuestAddress{slot(at_guid2)},mf::MF_MT_FRAME_RATE);store64(slot(at_time),0);
                                if(!failed(co_await com(type,8,{slot(at_guid2),slot(at_time)}))){
                                    const auto rate=load64(slot(at_time));const auto numerator=rate>>32,denominator=rate&0xffffffffULL;
                                    if(numerator && denominator)frame=static_cast<std::int64_t>((denominator*10000000ULL+numerator/2)/numerator);
                                }
                            }
                            (void)co_await release(type);(void)co_await release(handler);(void)co_await release(sd);
                        }
                    }
                    need(video,mf_e_invalidrequest);
                    auto* x=find(self,Kind::Player);need(x!=nullptr && !x->player.shutdown,mf_e_shutdown);
                    x->player.ops.push_back(Op::Step);x->player.seek.reset();
                    const auto hr=co_await start_session(session,position+frame);
                    if(failed(hr)){if(auto* y=find(self,Kind::Player);y && !y->player.ops.empty())y->player.ops.pop_back();fail(static_cast<std::uint32_t>(hr));}
                }else if(name=="SetPosition"){
                    zero_guid(arg(1));const auto value=read_position(arg(2));need(value.has_value(),e_invalidarg);
                    need(p.item!=0 && !p.clearing,mf_e_invalidrequest);
                    if(p.state==state_playing || p.state==state_paused){
                        p.ops.push_back(p.state==state_playing?Op::Seek:Op::SeekPause);
                        const auto session=p.session;
                        const auto hr=co_await start_session(session,value);
                        if(failed(hr)){if(auto* x=find(self,Kind::Player);x && !x->player.ops.empty())x->player.ops.pop_back();fail(static_cast<std::uint32_t>(hr));}
                    }else{
                        // 停止中：記住位置，下次 Play 由此開始。
                        p.seek=value;post(self,ev_position_set,0,p.item);(void)co_await wake(self);
                    }
                }else if(name=="GetPosition"){
                    zero_guid(arg(1));need(arg(2)!=0,e_pointer);need(p.item!=0,mf_e_invalidrequest);
                    std::int64_t position=0;
                    if(p.state==state_playing || p.state==state_paused){
                        const auto hr=co_await clock_time(p.session,position);if(failed(hr))fail(static_cast<std::uint32_t>(hr));
                    }else if(p.seek)position=*p.seek;
                    else if(const auto* io=find(p.item,Kind::Item);io && io->item.has_start)position=io->item.start;
                    write_i8(arg(2),position);
                }else if(name=="GetDuration"){
                    zero_guid(arg(1));need(arg(2)!=0,e_pointer);need(p.item!=0,mf_e_invalidrequest);
                    const auto* io=find(p.item,Kind::Item);need(io!=nullptr,mf_e_invalidrequest);
                    std::int64_t value=0;bool found=false;const auto hr=co_await pd_duration(io->item.pd,value,found);
                    if(failed(hr))fail(static_cast<std::uint32_t>(hr));
                    if(found)write_ui8(arg(2),static_cast<std::uint64_t>(value));else write_empty(arg(2));
                }else if(name=="SetRate"){
                    const auto rate=float_arg(1);need(std::isfinite(rate),e_invalidarg);need(rate!=0.0f,mf_e_out_of_range);
                    need(p.item!=0,mf_e_invalidrequest);
                    std::uint64_t control=0;
                    auto hr=co_await get_service(p.session,mf::MF_RATE_CONTROL_SERVICE,mf::iid_RateControl,control);
                    if(!failed(hr))hr=co_await com(control,3,{0,fbits(rate)},1U<<2);
                    (void)co_await release(control);
                    if(failed(hr))fail(static_cast<std::uint32_t>(hr));
                }else if(name=="GetRate"){need(arg(1)!=0,e_pointer);store32(arg(1),std::bit_cast<std::uint32_t>(p.rate));}
                else if(name=="GetSupportedRates"){
                    need(arg(2)!=0 && arg(3)!=0,e_pointer);need(p.item!=0,mf_e_invalidrequest);
                    std::uint64_t support=0;
                    auto hr=co_await get_service(p.session,mf::MF_RATE_CONTROL_SERVICE,mf::iid_RateSupport,support);
                    const std::uint64_t direction=u32(1)?0U:1U;
                    if(!failed(hr))hr=co_await com(support,3,{direction,0,arg(2)});
                    if(!failed(hr))hr=co_await com(support,4,{direction,0,arg(3)});
                    (void)co_await release(support);
                    if(failed(hr))fail(static_cast<std::uint32_t>(hr));
                }else if(name=="CreateMediaItemFromURL" || name=="CreateMediaItemFromObject"){
                    const bool sync=u32(2)!=0;const auto user=arg(3);
                    need(arg(1)!=0,e_pointer);
                    if(sync)need(arg(4)!=0,e_pointer);
                    if(arg(4))put_pointer(arg(4),0);
                    std::uint64_t item=0;
                    const bool by_url=name=="CreateMediaItemFromURL";
                    const auto hr=co_await open_item(self,by_url?arg(1):0,by_url?0:arg(1),user,item);
                    if(sync){
                        if(failed(hr))fail(static_cast<std::uint32_t>(hr));
                        put_pointer(arg(4),item);
                    }else{
                        // 非同步：結果（含失敗）以 MEDIAITEM_CREATED 事件交付；事件持有自己的參考。
                        Pending e;e.type=ev_item_created;e.hr=static_cast<std::uint32_t>(hr);e.item=item;e.user_data=user;(void)enqueue(self,e);
                        (void)co_await drop(item);
                        (void)co_await wake(self);
                    }
                }else if(name=="SetMediaItem"){
                    need(arg(1)!=0,e_invalidarg);
                    const auto hr=co_await set_media_item(self,arg(1));
                    if(failed(hr))fail(static_cast<std::uint32_t>(hr));
                }else if(name=="ClearMediaItem"){
                    need(p.item!=0 && !p.setting && !p.clearing,mf_e_invalidrequest);
                    p.clearing=true;const auto session=p.session;
                    // SetTopology(MFSESSION_SETTOPOLOGY_CLEAR_CURRENT, NULL)：停止並放開目前的拓撲。
                    const auto hr=co_await com(session,7,{4,0});
                    if(failed(hr)){if(auto* x=find(self,Kind::Player))x->player.clearing=false;fail(static_cast<std::uint32_t>(hr));}
                }else if(name=="GetMediaItem"){
                    out(arg(1));need(p.item!=0,mf_e_not_found);hold(p.item);put_pointer(arg(1),p.item);
                }else if(name=="GetVolume"){need(arg(1)!=0,e_pointer);store32(arg(1),std::bit_cast<std::uint32_t>(p.volume));}
                else if(name=="SetVolume"){
                    const auto v=float_arg(1);need(v>=0 && v<=1,e_invalidarg);p.volume=v;(void)co_await apply_audio(self);
                }else if(name=="GetBalance"){need(arg(1)!=0,e_pointer);store32(arg(1),std::bit_cast<std::uint32_t>(p.balance));}
                else if(name=="SetBalance"){
                    const auto v=float_arg(1);need(v>=-1 && v<=1,e_invalidarg);p.balance=v;(void)co_await apply_audio(self);
                }else if(name=="GetMute"){need(arg(1)!=0,e_pointer);store32(arg(1),p.mute?1U:0U);}
                else if(name=="SetMute"){p.mute=u32(1)!=0;(void)co_await apply_audio(self);}
                else if(name=="GetVideoWindow"){need(arg(1)!=0,e_pointer);put_pointer(arg(1),p.video_window);}
                else if(name=="SetVideoSourceRect" || name=="SetAspectRatioMode" || name=="SetBorderColor"){
                    const auto saved_source=p.source;const auto saved_aspect=p.aspect,saved_border=p.border;
                    if(name=="SetVideoSourceRect"){
                        need(arg(1)!=0,e_pointer);std::array<float,4> r{};
                        for(unsigned c=0;c<4;++c)r[c]=std::bit_cast<float>(load32(arg(1)+c*4));
                        need(r[0]>=0 && r[1]>=0 && r[2]<=1 && r[3]<=1 && r[0]<r[2] && r[1]<r[3],e_invalidarg);
                        p.source=r;
                    }else if(name=="SetAspectRatioMode"){need(!(u32(1)&~3U),e_invalidarg);p.aspect=u32(1);}
                    else p.border=u32(1)&0xffffffU;
                    std::uint64_t control=0;
                    if(!failed(co_await display(self,control))){
                        std::uint64_t hr=0;
                        if(auto* x=find(self,Kind::Player)){
                            if(name=="SetVideoSourceRect"){
                                for(unsigned c=0;c<4;++c)store32(slot(at_rect)+c*4,std::bit_cast<std::uint32_t>(x->player.source[c]));
                                hr=co_await com(control,5,{slot(at_rect),0});
                            }else if(name=="SetAspectRatioMode")hr=co_await com(control,7,{u32(1)});
                            else hr=co_await com(control,13,{u32(1)&0xffffffU});
                        }
                        (void)co_await release(control);
                        if(failed(hr)){
                            if(auto* x=find(self,Kind::Player)){x->player.source=saved_source;x->player.aspect=saved_aspect;x->player.border=saved_border;}
                            fail(static_cast<std::uint32_t>(hr));
                        }
                    }
                }else if(name=="GetVideoSourceRect" || name=="GetAspectRatioMode" || name=="GetBorderColor"){
                    need(arg(1)!=0,e_pointer);
                    std::uint64_t control=0;
                    if(!failed(co_await display(self,control))){
                        std::uint64_t hr=0;
                        if(name=="GetVideoSourceRect")hr=co_await com(control,6,{arg(1),0});
                        else if(name=="GetAspectRatioMode")hr=co_await com(control,8,{arg(1)});
                        else hr=co_await com(control,14,{arg(1)});
                        (void)co_await release(control);
                        if(failed(hr))fail(static_cast<std::uint32_t>(hr));
                    }else if(auto* x=find(self,Kind::Player)){
                        if(name=="GetVideoSourceRect"){for(unsigned c=0;c<4;++c)store32(arg(1)+c*4,std::bit_cast<std::uint32_t>(x->player.source[c]));}
                        else if(name=="GetAspectRatioMode")store32(arg(1),x->player.aspect);
                        else store32(arg(1),x->player.border);
                    }
                }else if(name=="GetNativeVideoSize" || name=="GetIdealVideoSize"){
                    need(arg(1) || arg(2),e_pointer);
                    std::uint64_t control=0;auto hr=co_await display(self,control);
                    if(!failed(hr))hr=co_await com(control,name=="GetNativeVideoSize"?3U:4U,{arg(1),arg(2)});
                    (void)co_await release(control);
                    if(failed(hr))fail(static_cast<std::uint32_t>(hr));
                }else if(name=="UpdateVideo"){
                    std::uint64_t control=0;auto hr=co_await display(self,control);
                    if(!failed(hr)){
                        // 目的矩形為視訊視窗的工作區。
                        const auto window=p.video_window;
                        if(code_of([&]{ensure();m.fill(GuestAddress{slot(at_rect)},0,16);}))hr=e_outofmemory;
                        else if(co_await api("user32.dll","GetClientRect",{window,slot(at_rect)})&0xffffffffULL)hr=co_await com(control,5,{0,slot(at_rect)});
                        if(!failed(hr))hr=co_await com(control,11,{});
                    }
                    (void)co_await release(control);
                    if(failed(hr))fail(static_cast<std::uint32_t>(hr));
                }else if(name=="InsertEffect"){
                    need(arg(1)!=0,e_pointer);
                    std::uint64_t typed=0,identity=0;
                    (void)co_await query(arg(1),mf::iid_Transform,typed);
                    if(!typed)(void)co_await query(arg(1),mf::iid_Activate,typed);
                    auto hr=typed?co_await query(arg(1),mf::unknown,identity):std::uint64_t{e_invalidarg};
                    (void)co_await release(typed);
                    auto* x=find(self,Kind::Player);
                    if(!failed(hr) && (!x || x->player.shutdown))hr=mf_e_shutdown;
                    if(!failed(hr) && x){
                        for(const auto& e:x->player.effects)if(e.object==identity)hr=mf_e_invalidrequest;
                        if(!failed(hr) && x->player.effects.size()>=64)hr=e_outofmemory;
                        if(!failed(hr))x->player.effects.push_back({identity,u32(2)!=0});
                    }
                    if(failed(hr)){(void)co_await release(identity);fail(static_cast<std::uint32_t>(hr));}
                }else if(name=="RemoveEffect"){
                    need(arg(1)!=0,e_pointer);
                    std::uint64_t identity=0;const auto hr=co_await query(arg(1),mf::unknown,identity);
                    (void)co_await release(identity);
                    if(failed(hr))fail(static_cast<std::uint32_t>(hr));
                    std::uint64_t removed=0;
                    if(auto* x=find(self,Kind::Player)){
                        auto& list=x->player.effects;
                        const auto f=std::find_if(list.begin(),list.end(),[&](const Effect& e){return e.object==identity;});
                        if(f!=list.end()){removed=f->object;list.erase(f);}
                    }
                    need(removed!=0,e_invalidarg);
                    (void)co_await release(removed);
                }else if(name=="RemoveAllEffects"){
                    auto list=std::move(p.effects);p.effects.clear();
                    for(const auto& e:list)(void)co_await release(e.object);
                }else result=e_notimpl;
            }
        }else result=e_notimpl;
    }
    catch(const Failure& f){result=f.code;}
    catch(const MemoryFault&){result=e_pointer;}
    catch(const std::bad_alloc&){result=e_outofmemory;}
    catch(const std::length_error&){result=e_outofmemory;}
    catch(const std::invalid_argument&){result=e_invalidarg;}
    catch(const std::exception&){result=e_fail;}
    call.return_to(gs,result);
    co_return std::nullopt;
    });
}
}
