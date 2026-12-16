#include <unistd.h>
#include <chrono>
#include <cstring>
#include "x64arm/windows_services.hpp"
#include "x64arm/audio.hpp"
#include "x64arm/shared_wake.hpp"
#include "x64arm/unicode.hpp"
#include "wasapi_interfaces.hpp"
#include "builtin_com_registry.hpp"
#include "audio_endpoints.hpp"
#include "wave_device_message.hpp"
#include "pcm_wave_format.hpp"
#include "x64arm/audio_channels.hpp"
#include "diagnostic_output.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <set>
#include <cstdlib>
#include <iostream>

namespace x64arm {
namespace {
using wasapi::Guid;
// 診斷：X64ARM_TRACE_AUDIO=start 時記錄串流生命週期（初始化、開始、停止、第一次提交）的宿主時間，
// 用來區分「串流開得晚」與「串流早已開始但只送靜音」；未設定時只多一次靜態旗標檢查。
// 共用模式混音格式的取樣率，即模擬端點的裝置設定（Windows 允許 44.1 或 48 kHz 等）。預設 44.1 kHz：
// 常見遊戲／音樂素材為 44.1 kHz，客體（例如 Chromium WebAudio 的 SincResampler）不必再整段重新取樣；
// 串流以本身取樣率交給 Core Audio，轉成宿主裝置取樣率由系統轉換器完成。X64ARM_WASAPI_MIX_RATE 可指定 8000–192000。
std::uint32_t wasapi_mix_rate(){
    static const std::uint32_t rate=[] {
        const auto* setting=std::getenv("X64ARM_WASAPI_MIX_RATE");if(!setting || !*setting)return 44100U;
        const auto value=std::strtoul(setting,nullptr,10);return value>=8000 && value<=192000?static_cast<std::uint32_t>(value):44100U;
    }();
    return rate;
}
void trace_audio_event(const char* kind,const void* stream,std::uint32_t value=0){
    static const bool enabled=[] {const auto* trace=std::getenv("X64ARM_TRACE_AUDIO");return trace && std::string_view(trace)=="start";}();
    if(!enabled)return;
    const auto unix_us=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    std::fprintf(stderr,"wasapi_event kind=%s unix_us=%lld pid=%d stream=%p value=%u\n",kind,static_cast<long long>(unix_us),
        static_cast<int>(::getpid()),stream,static_cast<unsigned>(value));
}
constexpr std::uint32_t pointer_error=0x80004003U,invalid=0x80070057U,no_interface=0x80004002U,
    not_initialized=0x88890001U,already_initialized=0x88890002U,not_stopped=0x88890005U,
    too_large=0x88890006U,out_of_order=0x88890007U,unsupported_format=0x88890008U,
    invalid_size=0x88890009U,operation_pending=0x8889000bU,exclusive_denied=0x8889000eU;
// 共用模式可接受的 AUDCLNT_STREAMFLAGS_*／AUDCLNT_SESSIONFLAGS_*：事件驅動、不保存音量、調整取樣率、轉換品質、工作階段顯示與自動轉換格式。
// 取樣率與格式一律由 Core Audio 轉換器完成，品質旗標不需另外處理；工作階段旗標只影響混音器介面的顯示。
// 跨程序工作階段（0x10000）與回錄（0x20000）沒有對應的實作，維持拒絕。
constexpr std::uint32_t event_callback=0x00040000U,rate_adjust=0x00100000U,
    supported_stream_flags=event_callback|0x00080000U|rate_adjust|0x08000000U|0x10000000U|0x20000000U|0x40000000U|0x80000000U;
constexpr Guid unknown{0,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
constexpr Guid factory_iid{1,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
constexpr Guid float_format{3,0,0,0,0,0,0x10,0,0x80,0,0,0xaa,0,0x38,0x9b,0x71};
enum Kind:unsigned {Enumerator,Collection,Device,Endpoint,Properties,Client,Render,Clock,Volume,SessionControl,Client2,Activation,Factory,SimpleVolume,
    SpatialClient,FormatEnumerator,SpatialStream,SpatialObject,ClockAdjustment};
constexpr Guid interfaces[]{
    {0xd2,0x64,0x56,0xa9,0x14,0x96,0x35,0x4f,0xa7,0x46,0xde,0x8d,0xb6,0x36,0x17,0xe6},
    {0xbe,0xa1,0xd7,0x0b,0x1a,0x7a,0xdb,0x44,0x83,0x97,0xcc,0x53,0x92,0x38,0x7b,0x5e},
    {0x3f,0x06,0x66,0xd6,0x87,0x15,0x43,0x4e,0x81,0xf1,0xb9,0x48,0xe8,0x07,0x36,0x3f},
    {0x88,0x97,0xe0,0x1b,0x94,0x68,0x89,0x40,0x85,0x86,0x9a,0x2a,0x6c,0x26,0x5a,0xc5},
    {0xeb,0x8e,0x6d,0x88,0xf2,0x8c,0x46,0x44,0x8d,0x02,0xcd,0xba,0x1d,0xbd,0xcf,0x99},
    {0x4c,0xad,0xb9,0x1c,0xfa,0xdb,0x32,0x4c,0xb1,0x78,0xc2,0xf5,0x68,0xa7,0x03,0xb2},
    {0xfc,0xac,0x94,0xf2,0x46,0x31,0x83,0x44,0xa7,0xbf,0xad,0xdc,0xa7,0xc2,0x60,0xe2},
    {0x4f,0x31,0x63,0xcd,0xba,0x3f,0x1b,0x4a,0x81,0x2c,0xef,0x96,0x35,0x87,0x28,0xe7},
    {0x87,0x48,0x01,0x93,0x2d,0x24,0x68,0x40,0x8a,0x15,0xcf,0x5e,0x93,0xb9,0x0f,0xe3},
    {0x99,0xa5,0xb1,0xf4,0x66,0x72,0x19,0x43,0xa8,0xca,0xe7,0x0a,0xcb,0x11,0xe8,0xcd},
    {0xcd,0x78,0x67,0x72,0x0a,0xf6,0xda,0x4e,0x82,0xde,0xe4,0x76,0x10,0xcd,0x78,0xaa},
    {0x78,0x2d,0xa2,0x72,0xe4,0xcd,0x1d,0x43,0xb8,0xcc,0x84,0x3a,0x71,0x19,0x9b,0x6d},factory_iid,
    {0x98,0x54,0xce,0x87,0xd6,0x68,0xe5,0x44,0x92,0x15,0x6d,0xa4,0x7e,0xf8,0x83,0xd8},
    {0x66,0xe0,0xf8,0xbb,0xaa,0xaa,0xbe,0x49,0x9a,0x4d,0xfd,0x2a,0x85,0x8e,0xa2,0x7f},  // ISpatialAudioClient
    {0x58,0xa8,0xda,0xdc,0x5a,0x89,0x22,0x4a,0xa5,0xeb,0x67,0xbd,0xa5,0x06,0x09,0x6d},  // IAudioFormatEnumerator
    {0x73,0xf4,0xb5,0xba,0x23,0xb4,0x7b,0x47,0x85,0xf5,0xb5,0xa3,0x32,0xa0,0x41,0x53},  // ISpatialAudioObjectRenderStream
    {0x67,0x89,0xe2,0xdd,0x1b,0x52,0xe5,0x46,0x8f,0x00,0xbd,0x6f,0x2b,0xc8,0xab,0x1d},  // ISpatialAudioObject
    {0xa0,0xc0,0xe4,0xf6,0xd9,0x46,0xb8,0x4f,0xbe,0x21,0x57,0xa3,0xef,0x2b,0x62,0x6c}}; // IAudioClockAdjustment
// 衍生介面的基底：ISpatialAudioObjectRenderStreamBase／ISpatialAudioObjectBase 與衍生介面共用同一個 vtable 前段。
constexpr Guid spatial_stream_base{0x03,0xf4,0xaa,0xfe,0xd8,0xc1,0x0d,0x45,0xaa,0x05,0xe0,0xcc,0xee,0x75,0x02,0xa8};
constexpr Guid spatial_object_base{0xf2,0xb8,0xe0,0xcc,0x4d,0x8d,0xfb,0x4e,0xa8,0xcf,0x3d,0x6e,0xcf,0x1c,0x30,0xe0};
struct Method {std::string_view name;unsigned args;std::uint32_t wide{},narrow{};};
constexpr Method common[]={{"QueryInterface",3},{"AddRef",1},{"Release",1}};
constexpr Method enumerator[]={{"E_EnumAudioEndpoints",4,0,6},{"E_GetDefaultAudioEndpoint",4,0,6},{"E_GetDevice",3},{"E_Register",2},{"E_Unregister",2}};
constexpr Method collection[]={{"D_GetCount",2},{"D_Item",3,0,2}};
constexpr Method device[]={{"D_Activate",5,0,4},{"D_OpenPropertyStore",3,0,2},{"D_GetId",2},{"D_GetState",2}};
constexpr Method endpoint[]={{"D_GetDataFlow",2}};
constexpr Method properties[]={{"P_GetCount",2},{"P_GetAt",3,0,2},{"P_GetValue",3},{"P_SetValue",3},{"P_Commit",1}};
constexpr Method client[]={{"A_Initialize",7,24,6},{"A_GetBufferSize",2},{"A_GetStreamLatency",2},{"A_GetCurrentPadding",2},{"A_IsFormatSupported",4,0,2},{"A_GetMixFormat",2},{"A_GetDevicePeriod",3},{"A_Start",1},{"A_Stop",1},{"A_Reset",1},{"A_SetEventHandle",2},{"A_GetService",3}};
constexpr auto client2=[] {std::array<Method,std::size(client)+3> result{};std::copy(std::begin(client),std::end(client),result.begin());result[12]={"A_IsOffloadCapable",3,0,2};result[13]={"A_SetClientProperties",2};result[14]={"A_GetBufferSizeLimits",5,0,4};return result;}();
constexpr Method activation[]={{"O_GetActivateResult",3}};
constexpr Method render[]={{"R_GetBuffer",3,0,2},{"R_ReleaseBuffer",3,0,6}};
constexpr Method clock_methods[]={{"C_GetFrequency",2},{"C_GetPosition",3},{"C_GetCharacteristics",2}};
constexpr Method volume[]={{"V_GetChannelCount",2},{"V_SetChannelVolume",3,0,2},{"V_GetChannelVolume",3,0,2},{"V_SetAllVolumes",3,0,2},{"V_GetAllVolumes",3,0,2}};
constexpr Method session_control[]={{"S_GetState",2},{"S_GetDisplayName",2},{"S_SetDisplayName",3},{"S_GetIconPath",2},{"S_SetIconPath",3},{"S_GetGroupingParam",2},{"S_SetGroupingParam",3},{"S_Register",2},{"S_Unregister",2}};
constexpr Method factory[]={{"F_CreateInstance",4},{"F_LockServer",2,0,2}};
constexpr Method simple_volume[]={{"SV_SetMasterVolume",3},{"SV_GetMasterVolume",2},{"SV_SetMute",3,0,2},{"SV_GetMute",2}};
constexpr Method spatial_client[]={{"SC_GetStaticObjectPosition",5,0,2},{"SC_GetNativeStaticObjectTypeMask",2},{"SC_GetMaxDynamicObjectCount",2},
    {"SC_GetSupportedAudioObjectFormatEnumerator",2},{"SC_GetMaxFrameCount",3},{"SC_IsAudioObjectFormatSupported",2},{"SC_IsSpatialAudioStreamAvailable",3},
    {"SC_ActivateSpatialAudioStream",4}};
constexpr Method format_enumerator[]={{"SF_GetCount",2},{"SF_GetFormat",3,0,2}};
constexpr Method spatial_stream[]={{"SS_GetAvailableDynamicObjectCount",2},{"SS_GetService",3},{"SS_Start",1},{"SS_Stop",1},{"SS_Reset",1},
    {"SS_BeginUpdatingAudioObjects",3},{"SS_EndUpdatingAudioObjects",1},{"SS_ActivateSpatialAudioObject",3,0,2}};
constexpr Method spatial_object[]={{"SO_GetBuffer",3},{"SO_SetEndOfStream",2,0,2},{"SO_IsActive",2},{"SO_GetAudioObjectType",2},{"SO_SetPosition",4},{"SO_SetVolume",2}};
constexpr Method clock_adjustment[]={{"CA_SetSampleRate",2}};
std::span<const Method> methods(Kind k){switch(k){case Enumerator:return enumerator;case Collection:return collection;case Device:return device;case Endpoint:return endpoint;case Properties:return properties;case Client:return client;case Client2:return client2;case Activation:return activation;case Render:return render;case Clock:return clock_methods;case Volume:return volume;case SessionControl:return session_control;case Factory:return factory;case SimpleVolume:return simple_volume;
    case SpatialClient:return spatial_client;case FormatEnumerator:return format_enumerator;case SpatialStream:return spatial_stream;case SpatialObject:return spatial_object;case ClockAdjustment:return clock_adjustment;}return {};}
// 輸出串流的物件種類（輪詢事件節奏、等待判斷只處理一次）。
constexpr bool stream_owner(Kind k){return k==Client || k==SpatialStream;}
// 舊版固定 ID；WinMM 的 DRV_QUERYFUNCTIONINSTANCEID 仍回傳它，視為系統預設播放端點的別名。
constexpr std::u16string_view legacy_device_id=wave::output_id;
struct Property {Guid guid;std::uint32_t pid;};
constexpr Property property_keys[]{
    {{0x4e,0x25,0x5c,0xa4,0x1c,0xdf,0xfd,0x4e,0x80,0x20,0x67,0xd1,0x46,0xa8,0x50,0xe0},14}, // PKEY_Device_FriendlyName
    {{0x03,0xd8,0xa5,0x1d,0x92,0xd4,0xdd,0x4e,0x8c,0x23,0xe0,0xc0,0xff,0xee,0x7f,0x0e},3},  // PKEY_AudioEndpoint_PhysicalSpeakers
    {{0x4d,0x06,0x9f,0xf1,0x2c,0x08,0x27,0x4e,0xbc,0x73,0x68,0x82,0xa1,0xbb,0x8e,0x4c},0},  // PKEY_AudioEngine_DeviceFormat
    {{0xc8,0x4f,0xc3,0x78,0x4a,0x10,0xca,0x4a,0x9e,0xa4,0x52,0x4d,0x52,0x99,0x6e,0x57},256},// DEVPKEY_Device_InstanceId
    {{0x4e,0x25,0x5c,0xa4,0x1c,0xdf,0xfd,0x4e,0x80,0x20,0x67,0xd1,0x46,0xa8,0x50,0xe0},2},  // PKEY_Device_DeviceDesc
    {{0x03,0xd8,0xa5,0x1d,0x92,0xd4,0xdd,0x4e,0x8c,0x23,0xe0,0xc0,0xff,0xee,0x7f,0x0e},0},  // PKEY_AudioEndpoint_FormFactor
    {{0x03,0xd8,0xa5,0x1d,0x92,0xd4,0xdd,0x4e,0x8c,0x23,0xe0,0xc0,0xff,0xee,0x7f,0x0e},4},  // PKEY_AudioEndpoint_GUID
    {{0x6e,0x51,0x6e,0x02,0x14,0xb8,0x4b,0x41,0x83,0xcd,0x85,0x6d,0x6f,0xef,0x48,0x22},2}}; // PKEY_DeviceInterface_FriendlyName
// 端點目錄與 WinMM、DirectSound 共用（audio_endpoints.hpp）。
using EndpointInfo=audio_endpoint::Endpoint;
inline std::vector<EndpointInfo> render_endpoints(){return audio_endpoint::render();}
using audio_endpoint::form_factor;
struct PointerError {};
struct Stream;
// Spatial Audio（ISpatialAudioClient）：物件格式固定為 48 kHz 單聲道 float，每個處理週期 10 ms（480 frames）。
// 靜態聲道與動態物件依位置以聲像混成立體聲，經與共用模式 WASAPI 相同的 PCM 佇列與事件節奏輸出。
constexpr std::uint32_t spatial_rate=48000,spatial_static_types=0x3fffeU;
constexpr std::uint32_t spatial_destroyed=0x88890100U,spatial_out_of_order=0x88890101U,spatial_invalidated=0x88890102U,
    spatial_no_more_objects=0x88890103U,spatial_property_not_supported=0x88890104U,spatial_stream_not_available=0x88890107U,
    spatial_stream_not_stopped=0x8889010aU,spatial_static_not_available=0x8889010bU,spatial_already_active=0x8889010cU;
// 可同時使用的動態物件數。預設 0，與 Windows 預設（空間音效關閉）相同：只提供端點本身的靜態聲道，其餘靜態聲道照樣混音。
// X64ARM_SPATIAL_AUDIO_OBJECTS（0～256）模擬開啟 Windows Sonic 等空間音效格式，供對照與 Smoke。
std::uint32_t spatial_dynamic_objects(){
    static const std::uint32_t value=[] {const auto* text=std::getenv("X64ARM_SPATIAL_AUDIO_OBJECTS");if(!text || !*text)return 0U;
        const auto parsed=std::strtoul(text,nullptr,10);return parsed<=256?static_cast<std::uint32_t>(parsed):0U;}();
    return value;
}
constexpr bool spatial_static_type(std::uint32_t type){return type>=2 && type<=0x20000U && std::has_single_bit(type);}
// IMMDevice::Activate／ActivateAudioInterfaceAsync 的 pActivationParams（PROPVARIANT）：NULL 或 VT_EMPTY 等同沒有參數；啟用 ISpatialAudioClient 時
// 另接受 VT_BLOB 的 SpatialAudioClientActivationParams（tracingContextId、appId 兩個 GUID＋4 個版本整數，共 48 位元組），Windows 只用於遙測，
// 驗證可讀後忽略。FMOD 的 winsonic 輸出帶這個結構啟用，原本一律拒絕使 FMOD Studio 初始化失敗（Forza Horizon 6 隨後拋未處理的 C++ 例外）。
// 回傳 true 表示參數可接受；其他組合由呼叫端沿用原本的錯誤碼。
bool accepted_activation_params(GuestMemory& memory,std::uint64_t params,bool x86,bool spatial){
    if(!params)return true;
    const auto vt=memory.load(GuestAddress{params},16);
    if(vt==0)return true;
    if(!spatial || vt!=65)return false;
    const unsigned unit=x86?4U:8U;
    const auto size=static_cast<std::uint32_t>(memory.load(GuestAddress{params+8},32));
    const auto blob=memory.load(GuestAddress{params+8+unit},x86?32:64);
    if(size!=48 || !blob)return false;
    memory.check(GuestAddress{blob},size,Access::Read);
    return true;
}
struct SpatialPosition {float x{},y{},z{};};
// 各靜態聲道在聽者座標（x 右、y 上、z 後，單位球面）上的標準位置：前置 ±30°、側置 ±90°、後置 ±135°、上下層仰角 ±45°。
SpatialPosition spatial_static_position(std::uint32_t type){
    constexpr float h=0.70710678F;
    switch(type){
        case 0x2:return {-0.5F,0,-0.8660254F};case 0x4:return {0.5F,0,-0.8660254F};case 0x8:return {0,0,-1};case 0x10:return {};
        case 0x20:return {-1,0,0};case 0x40:return {1,0,0};case 0x80:return {-h,0,h};case 0x100:return {h,0,h};
        case 0x200:return {-0.5F*h,h,-0.8660254F*h};case 0x400:return {0.5F*h,h,-0.8660254F*h};case 0x800:return {-0.5F,h,0.5F};case 0x1000:return {0.5F,h,0.5F};
        case 0x2000:return {-0.5F*h,-h,-0.8660254F*h};case 0x4000:return {0.5F*h,-h,-0.8660254F*h};case 0x8000:return {-0.5F,-h,0.5F};case 0x10000:return {0.5F,-h,0.5F};
        case 0x20000:return {0,0,1};default:return {};
    }
}
// 立體聲聲像：前方 ±30° 兩支虛擬喇叭的切線定律（等功率），超出範圍貼齊該側、後方鏡射到前方；正上下方與原點置中。
// 因此前左／前右靜態聲道完全落在各自一側，中置與低音各以 −3 dB 分到兩側。
std::pair<float,float> spatial_stereo(SpatialPosition position){
    if(!std::isfinite(position.x) || !std::isfinite(position.z) || (position.x==0 && position.z==0))return {0.70710678F,0.70710678F};
    constexpr float half_pi=1.5707964F,pi=3.1415927F,limit=0.52359878F;
    auto azimuth=std::atan2(position.x,-position.z);
    if(azimuth>half_pi)azimuth=pi-azimuth;else if(azimuth<-half_pi)azimuth=-pi-azimuth;
    const float t=std::tan(std::clamp(azimuth,-limit,limit))/std::tan(limit),left=1-t,right=1+t,norm=std::sqrt(left*left+right*right);
    return {left/norm,right/norm};
}
// 一個 ISpatialAudioObject：客體緩衝（每週期 frames 個 float）、位置與音量跨週期保留，結束 frame 數只用於標記的那個週期。
struct SpatialVoice {
    std::uint32_t type{};std::uint64_t buffer{};
    SpatialPosition position{0,0,-1};float volume{1};
    std::uint64_t written_pass{},end_pass{};std::uint32_t end_frames{};bool active{true};
};
struct SpatialRender {
    std::uint32_t static_mask{},max_dynamic{},category{},frames{};std::uint64_t notify{},pass{};
    std::vector<std::shared_ptr<SpatialVoice>> voices; // 目前作用中的物件
    bool updating{},destroyed{};
    std::uint32_t dynamic_active() const {return static_cast<std::uint32_t>(std::count_if(voices.begin(),voices.end(),[](const auto& v){return v->type==1;}));}
    std::uint32_t available() const {const auto used=dynamic_active();return max_dynamic>used?max_dynamic-used:0;}
};
struct Session {
    std::u16string display,icon;Guid grouping{};
    std::vector<std::weak_ptr<Stream>> streams;
    std::set<std::uint64_t> notifications;
    float volume{1};bool muted{};
    std::uint32_t state{2};unsigned controls{};
};
struct Stream {
    std::string device; // 空字串＝跟隨系統預設輸出
    std::shared_ptr<audio::Buffer> pcm=std::make_shared<audio::Buffer>();
    std::unique_ptr<audio::Output> output;
    PcmWaveFormat format;bool initialized{},started{},locked{},closed{};
    std::shared_ptr<Session> session;
    std::uint32_t flags{},capacity{},requested{},category{},options{};
    std::uint64_t data{},event{},clock_frames{},observed_frames{},event_origin_frames{},event_periods{};
    std::array<float,18> volumes=[] {std::array<float,18> result;result.fill(1);return result;}();
    std::shared_ptr<SpatialRender> spatial; // ISpatialAudioObjectRenderStream 的物件混音狀態
    // 診斷（X64ARM_TRACE_AUDIO=start／1／stats）：客體補資料與事件節奏，定位斷續來源。
    struct Stats {std::uint64_t releases{},frames{},events{},catchups{},requested{};double max_release_gap{},max_event_gap{};
        std::chrono::steady_clock::time_point last_release{},last_event{},last_report{};std::uint64_t starved{},runs{},thread{};int priority{},base_priority{};bool multimedia{};
        // 診斷視窗內客體送出 PCM 的峰值（0～1）與非零取樣框數，確認遊戲內確實有聲（不是只看沒欠載）。
        double peak{};std::uint64_t nonzero{};} stats;
};
void apply_stream_volume(Stream& stream){
    auto& pcm=*stream.pcm;
    const auto* session=stream.session.get();
    pcm.left=pcm.right=session?(session->muted?0:session->volume):1;
    pcm.channel_gains=stream.volumes;
}
// 共用模式緩衝的最小引擎週期數（預設 5，約 50 ms）：單核執行時音訊執行緒補資料常晚 20～40 ms，3 週期（30 ms）
// 會規律斷音（DQ3 遊戲內第一條串流欠載窗 24→2）。X64ARM_WASAPI_MIN_PERIODS 供同引擎對照。
std::uint64_t wasapi_min_periods(){static const std::uint64_t value=[] {const auto* v=std::getenv("X64ARM_WASAPI_MIN_PERIODS");
    const auto parsed=v && *v?std::strtoull(v,nullptr,10):5ULL;return parsed>=1 && parsed<=20?parsed:5ULL;}();return value;}
bool audio_stats_enabled(){static const bool value=[] {const auto* trace=std::getenv("X64ARM_TRACE_AUDIO");
    return trace && (std::string_view(trace)=="start" || std::string_view(trace)=="1" || std::string_view(trace)=="stats");}();return value;}
// 診斷：X64ARM_TRACE_AUDIO_OPEN=1 時，空間音訊串流啟用與 IAudioClient::Initialize 各印一行分段耗時（端點檢查、開啟宿主輸出、其餘），
// 用來找全停期間的音訊開啟成本。預設關閉。
bool trace_audio_open(){static const bool value=std::getenv("X64ARM_TRACE_AUDIO_OPEN")!=nullptr;return value;}
double elapsed_ms(std::chrono::steady_clock::time_point from,std::chrono::steady_clock::time_point to){
    return from.time_since_epoch().count()?std::chrono::duration<double,std::milli>(to-from).count():0.0;}
struct Object {
    Kind canonical{};std::uint32_t refs{1};std::map<Kind,std::uint64_t> pointers;std::shared_ptr<Stream> stream;std::shared_ptr<Session> session;unsigned count{};std::set<std::uint64_t> notifications;
    std::uint64_t activated{},handler{};std::uint32_t activation_result{};bool ready{};
    std::shared_ptr<EndpointInfo> endpoint;std::vector<EndpointInfo> items;
    std::shared_ptr<SpatialVoice> voice;std::shared_ptr<SpatialRender> render; // ISpatialAudioObject
    std::uint64_t owned{}; // 物件釋放時一併歸還的客體配置（格式列舉器回傳的 WAVEFORMATEX）
};
struct Entry {std::shared_ptr<Object> object;Kind kind;};
// 共用引擎每秒 100 次處理；以累計 frame 算週期，不能用本次輪詢時刻重設相位。
// 非整百取樣率（例如 22050 Hz）也保留分數，不逐週期截斷或累加 callback 尾差。
constexpr std::uint64_t engine_periods_per_second=100;
std::uint64_t periods_at(std::uint64_t frames,unsigned rate){
    return frames/rate*engine_periods_per_second+frames%rate*engine_periods_per_second/rate;
}
std::uint64_t frames_at(std::uint64_t periods,unsigned rate){
    return periods/engine_periods_per_second*rate+
        (periods%engine_periods_per_second*rate+engine_periods_per_second-1)/engine_periods_per_second;
}
// 裝置管線：真實音訊引擎會先把資料從端點緩衝取進自己的混音與硬體 FIFO，GetCurrentPadding 不含這一段。
// 宿主上客體音訊執行緒補資料可能晚 20～40 ms（單核時要與主執行緒共用 vCPU），只填到要求延遲的遊戲佇列太淺，
// 一次排程延遲就欠載。串流跑過之後，回報量扣掉 3 個引擎週期（30 ms）的管線，遊戲會多寫這段，實際佇列因此多出同樣的餘裕。
// 開始前的預填照實回報；IAudioClock 位置仍是實際播放量。X64ARM_AUDIO_WASAPI_FIFO=0 關閉。
std::uint64_t wasapi_padding(const Stream& s){
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_AUDIO_WASAPI_FIFO");return !value || std::string_view(value)!="0";}();
    const auto queued=s.pcm->pcm.size()/s.pcm->frame_bytes();
    if(!enabled || (!s.started && !s.clock_frames))return queued;
    const auto pipeline=frames_at(3,s.format.rate);
    return queued>pipeline?queued-pipeline:0;
}
// 自動重設事件會合併多個到期週期；客體逐包填入時，尚有完整週期空間就保留一次追補通知。
// 只在協調者更新 Windows 物件；音訊 callback 不碰客體記憶體、handle 或排程狀態。
void signal_stream(Stream& s,RuntimeState& runtime,bool catchup=false){
    const auto event=runtime.wait_objects.find(s.event);
    if(event==runtime.wait_objects.end() || event->second.kind!=WaitObject::Kind::Event)return;
    event->second.set_signal(true);
    if(audio_stats_enabled()){
        const auto now=std::chrono::steady_clock::now();
        s.stats.max_event_gap=std::max(s.stats.max_event_gap,elapsed_ms(s.stats.last_event,now));
        s.stats.last_event=now;++s.stats.events;s.stats.catchups+=catchup;
    }
}
void advance(Stream& s){
    auto& p=*s.pcm;
    if(s.started)s.clock_frames+=p.rendered_frames-s.observed_frames;
    s.observed_frames=p.rendered_frames;
    const auto consumed=static_cast<std::size_t>(p.cursor);
    if(consumed){p.pcm.erase(p.pcm.begin(),p.pcm.begin()+static_cast<std::ptrdiff_t>(consumed*p.frame_bytes()));p.cursor-=static_cast<double>(consumed);}
}
}
struct WasapiState {std::map<std::uint64_t,Entry> objects;std::map<Kind,std::uint64_t> tables;std::map<Guid,std::weak_ptr<Session>> sessions;std::uint32_t locks{};};
bool wasapi::shared_mapping_call(const WasapiState* bridge,GuestMemory& memory,std::string_view name,
                                std::uint64_t object,std::uint64_t second,std::uint64_t third) noexcept {
    if(!bridge)return false;
    const auto found=bridge->objects.find(object);
    if(found==bridge->objects.end())return false;
    // 與 worker 使用同一視窗契約。跨頁逐段檢查，執行頁、外部 backing、尚未觀察或寫入時複製頁交回完整寫鎖。
    const auto private_range=[&](std::uint64_t address,std::uint64_t bytes){
        if(!address || !bytes || bytes>UINT64_MAX-address)return false;
        for(const auto end=address+bytes;address<end;){
            const auto window=memory.native_window(GuestAddress{address},2);
            if(!window.data || !window.after)return false;
            if(window.after>=end-address)return true;
            address+=window.after;
        }
        return true;
    };
    const auto kind=found->second.kind;
    if(kind==Client || kind==Client2)return (name=="A_GetBufferSize" || name=="A_GetCurrentPadding") && private_range(second,4);
    if(kind==Render)return name=="R_GetBuffer" && private_range(third,8);
    if(kind==Clock){
        if(name=="C_GetFrequency")return private_range(second,8);
        if(name=="C_GetPosition")return private_range(second,8) && (!third || private_range(third,8));
        return name=="C_GetCharacteristics" && private_range(second,4);
    }
    if(kind==SpatialStream){
        if(name=="SS_BeginUpdatingAudioObjects")return private_range(second,4) && private_range(third,4);
        return name=="SS_GetAvailableDynamicObjectCount" && private_range(second,4);
    }
    if(kind!=SpatialObject)return false;
    if(name=="SO_GetBuffer"){
        const auto& entry=*found->second.object;
        return private_range(second,8) && private_range(third,4) &&
            private_range(entry.voice->buffer,static_cast<std::uint64_t>(entry.render->frames)*4);
    }
    if(name=="SO_GetAudioObjectType" || name=="SO_IsActive")return private_range(second,4);
    return name=="SO_SetPosition" || name=="SO_SetVolume" || name=="SO_SetEndOfStream";
}
std::span<const WindowsServiceDescriptor> wasapi_service_descriptors(){
    static const auto table=[] {
        std::vector<WindowsServiceDescriptor> result{{"mmdevapi.dll","DllRegisterServer",0},{"mmdevapi.dll","DllUnregisterServer",0},
            {"mmdevapi.dll","DllGetClassObject",3},{"mmdevapi.dll","DllCanUnloadNow",0},{"mmdevapi.dll","ActivateAudioInterfaceAsync",5},{"audioses.dll","DllGetClassObject",3},{"audioses.dll","DllCanUnloadNow",0},{"internal-wasapi","ActivateWorker",1},{"internal-wasapi","ActivateReady",1}};
        for(const auto& m:common)result.push_back({"internal-wasapi",m.name,m.args,m.wide,0,m.narrow});
        for(unsigned k=0;k<=ClockAdjustment;++k)for(const auto& m:methods(static_cast<Kind>(k)))result.push_back({"internal-wasapi",m.name,m.args,m.wide,0,m.narrow});
        return result;
    }();return table;
}
bool WindowsServices::wasapi_waiting() const {
    if(!wasapi_)return false;
    for(const auto& [pointer,entry]:wasapi_->objects){(void)pointer;if(stream_owner(entry.kind) && entry.object->stream->started)return true;}
    return false;
}
std::uint64_t WindowsServices::wasapi_wakeup_ns() const {
    if(!wasapi_)return 0;
    std::uint64_t earliest=0;
    for(const auto& [pointer,entry]:wasapi_->objects){
        (void)pointer;if(!stream_owner(entry.kind))continue;const auto& s=*entry.object->stream;
        if(!s.started || !s.event)continue;
        std::lock_guard lock(s.pcm->mutex);
        const auto elapsed=s.clock_frames+s.pcm->rendered_frames-s.observed_frames-s.event_origin_frames;
        const auto next=frames_at(s.event_periods+1,s.format.rate);
        const auto remaining=next>elapsed?(next-elapsed)*UINT64_C(1000000000)/s.format.rate:1;
        earliest=earliest?std::min(earliest,remaining):remaining;
    }
    return earliest;
}
void WindowsServices::poll_wasapi(){
    if(!wasapi_)return;
    for(const auto& [pointer,entry]:wasapi_->objects){
        (void)pointer;if(!stream_owner(entry.kind))continue;auto& s=*entry.object->stream;
        std::lock_guard lock(s.pcm->mutex);advance(s);
        const auto periods=s.initialized?periods_at(s.clock_frames-s.event_origin_frames,s.format.rate):0;
        if(s.started && s.event && periods>s.event_periods){
            s.event_periods=periods;
            signal_stream(s,runtime_);
        }
        if(audio_stats_enabled() && s.started){
            const auto now=std::chrono::steady_clock::now();
            if(!s.stats.last_report.time_since_epoch().count())s.stats.last_report=now;
            else if(now-s.stats.last_report>=std::chrono::seconds(2)){
                auto& p=*s.pcm;
                diagnostic_output::print("wasapi_stats pid=%d stream=%p clock=%llu releases=%llu frames=%llu events=%llu max_release_gap_ms=%.1f max_event_gap_ms=%.1f starved_frames=%llu starved_runs=%llu padding=%zu capacity=%u catchup_events=%llu thread=%llu priority=%d base_priority=%d multimedia=%d peak=%.4f nonzero_frames=%llu unix_ms=%lld\n",
                    static_cast<int>(::getpid()),static_cast<const void*>(&s),static_cast<unsigned long long>(s.clock_frames),static_cast<unsigned long long>(s.stats.releases),
                    static_cast<unsigned long long>(s.stats.frames),static_cast<unsigned long long>(s.stats.events),s.stats.max_release_gap,s.stats.max_event_gap,
                    static_cast<unsigned long long>(p.starved_frames-s.stats.starved),static_cast<unsigned long long>(p.starved_runs-s.stats.runs),
                    p.pcm.size()/p.frame_bytes(),s.capacity,static_cast<unsigned long long>(s.stats.catchups),static_cast<unsigned long long>(s.stats.thread),s.stats.priority,s.stats.base_priority,s.stats.multimedia?1:0,s.stats.peak,static_cast<unsigned long long>(s.stats.nonzero),
                    static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()));
                s.stats.starved=p.starved_frames;s.stats.runs=p.starved_runs;s.stats.releases=s.stats.frames=s.stats.events=s.stats.catchups=0;
                s.stats.max_release_gap=s.stats.max_event_gap=0;s.stats.peak=0;s.stats.nonzero=0;s.stats.last_report=now;
            }
        }
    }
}
std::optional<std::uint32_t> WindowsServices::invoke_wasapi(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(service.symbol=="DllRegisterServer" || service.symbol=="DllUnregisterServer"){
        if(!runtime_.network.external_io && !registry_file_.empty())throw HostCallFault("比較模式不寫入持久 COM 登錄");
        static constexpr com_registry::ClassEntry classes[]{{wasapi::clsid,u"MMDeviceEnumerator class"}};
        const auto update=com_registry::update(runtime_.registry,registry_file_,registry_store_cache_,
            registry_view(0,x86_),classes,u"mmdevapi.dll",service.symbol=="DllUnregisterServer",runtime_.system_filetime());
        if(!update.error)for(const auto& path:update.changed)poll_registry_notifications(true,path,5);
        WindowsCall(state,memory,service).return_to(state,update.error);
        return std::nullopt;
    }
    if(!runtime_.network.external_io)throw HostCallFault("WASAPI 原生輸出不支援 deterministic compare");
    if(!wasapi_)wasapi_=std::make_shared<WasapiState>();auto& bridge=*wasapi_;
    const WindowsCall arg(state,memory,service);const auto name=service.symbol;
    const std::uint8_t bits=x86_?32:64;const unsigned unit=bits/8;
    const auto d=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
    const auto check=[&](std::uint64_t p,std::size_t n){if(!p)throw PointerError{};memory.check(GuestAddress{p},n,Access::Write);};
    const auto put=[&](std::uint64_t p,std::uint64_t value,std::uint8_t width=32){check(p,width/8);memory.store(GuestAddress{p},width,value);};
    const auto out=[&](unsigned i){check(arg(i),unit);put(arg(i),0,bits);};
    const auto guid=[&](std::uint64_t p){
        if(!p)throw PointerError{};Guid g{};memory.read(GuestAddress{p},g);
        if(const auto trace=std::getenv("X64ARM_TRACE_AUDIO");trace && std::string_view(trace)=="1"){
            std::fprintf(stderr,"wasapi_guid method=%.*s bytes=",static_cast<int>(name.size()),name.data());
            for(const auto byte:g)std::fprintf(stderr,"%02x",static_cast<unsigned>(byte));std::fprintf(stderr,"\n");
        }
        return g;
    };
    const auto allocation=[&](std::span<const std::uint8_t> data){const auto p=allocate_heap(memory,data.size());if(!p)throw std::bad_alloc{};memory.write(GuestAddress{p},data);return p;};
    const auto text=[&](std::u16string_view value){return allocation(utf16_bytes(value));};
    const auto mix=[] {
        std::vector<std::uint8_t> bytes(40);const auto store=[&](unsigned at,std::uint32_t value,unsigned count){for(unsigned i=0;i<count;++i)bytes[at+i]=static_cast<std::uint8_t>(value>>(8*i));};
        const auto rate=wasapi_mix_rate();
        const auto channels=audio::environment_enabled()?8U:2U;
        store(0,0xfffe,2);store(2,channels,2);store(4,rate,4);store(8,rate*channels*4,4);store(12,channels*4,2);store(14,32,2);store(16,22,2);store(18,32,2);store(20,audio::channel_mask(channels),4);std::copy(float_format.begin(),float_format.end(),bytes.begin()+24);return bytes;
    };
    const auto format=[&](std::uint64_t p){
        if(!p)throw PointerError{};
        auto value=read_pcm_wave_format(memory,p,true,true,8000,192000,{18,32,true,true});
        if(value && !audio::valid_channel_layout(value->channels,value->channel_mask))value.reset();
        return value;
    };
    const auto create=[&](const std::shared_ptr<Object>& object,Kind k){
        if(object->pointers.contains(k))return object->pointers.at(k);
        if(bridge.objects.size()>=1024)throw std::bad_alloc{};
        if(!bridge.tables.contains(k)){
            const auto extra=methods(k);const auto table=runtime_allocate(memory,{},(3+extra.size())*unit);
            for(unsigned i=0;i<3;++i)put(table+i*unit,resolve("internal-wasapi",common[i].name).value,bits);
            for(std::size_t i=0;i<extra.size();++i)put(table+(i+3)*unit,resolve("internal-wasapi",extra[i].name).value,bits);
            bridge.tables.emplace(k,table);
        }
        const auto p=allocate_heap(memory,unit);if(!p)throw std::bad_alloc{};
        try{put(p,bridge.tables.at(k),bits);object->pointers.emplace(k,p);bridge.objects.emplace(p,Entry{object,k});}catch(...){object->pointers.erase(k);(void)free_heap(memory,p,state);throw;}return p;
    };
    const auto make=[&](Kind k,std::shared_ptr<Stream> stream={},unsigned count=0){auto object=std::make_shared<Object>();object->canonical=k;object->stream=std::move(stream);object->count=count;return create(object,k);};
    const auto make_device=[&](const EndpointInfo& info){auto object=std::make_shared<Object>();object->canonical=Device;object->endpoint=std::make_shared<EndpointInfo>(info);return create(object,Device);};
    const auto present=[&](const EndpointInfo& info){const auto list=render_endpoints();return std::any_of(list.begin(),list.end(),[&](const auto& item){return item.device.uid==info.device.uid;});};
    const auto find_endpoint=[&](std::u16string id)->std::optional<EndpointInfo>{
        for(auto& c:id)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c-u'A'+u'a');
        auto list=render_endpoints();
        if(id==legacy_device_id || id==u"{e6327cad-dcec-4949-ae8a-991e976a79d2}"){if(!list.empty() && list.front().device.default_output)return list.front();return std::nullopt;}
        for(auto& item:list)if(item.id==id)return std::move(item);return std::nullopt;
    };
    const auto make_client=[&](Kind k,std::string host={}){
        auto object=std::make_shared<Object>();object->canonical=Client;object->stream=std::make_shared<Stream>();object->stream->device=std::move(host);
        const auto p=create(object,Client);
        try{return k==Client?p:create(object,k);}catch(...){bridge.objects.erase(p);(void)free_heap(memory,p,state);throw;}
    };
    const auto make_spatial_client=[&](const EndpointInfo& info){auto object=std::make_shared<Object>();object->canonical=SpatialClient;object->endpoint=std::make_shared<EndpointInfo>(info);return create(object,SpatialClient);};
    // Spatial Audio 物件格式：只接受格式列舉器提供的 48 kHz 單聲道 32-bit float（WAVE_FORMAT_IEEE_FLOAT 或對應的 EXTENSIBLE）。
    const auto object_format=[&](std::uint64_t p){
        if(!p)throw PointerError{};
        const auto value=read_pcm_wave_format(memory,p,true,true,8000,192000,{18,32,true,true});
        return value && value->floating && value->bits==32 && value->valid_bits==32 && value->channels==1 && value->rate==spatial_rate;
    };
    // float 引數：x86 在堆疊上的 32-bit 字組，x64 在對應位置的 XMM 暫存器低 32 位元。
    const auto float_arg=[&](unsigned i){
        std::uint32_t word=d(i);
        if(!x86_){word=0;for(unsigned b=0;b<4;++b)word|=static_cast<std::uint32_t>(state.xmm[i][b])<<(8*b);}
        return std::bit_cast<float>(word);
    };
    std::vector<GuestCallback> callbacks;std::uint64_t event_data=0;
    // X64ARM_TRACE_AUDIO_OPEN 的分段時間點（端點檢查開始／結束、宿主輸出開啟開始／結束）。
    std::chrono::steady_clock::time_point open_started{},open_checked{},open_output_start{},open_output_done{};
    const auto endpoint_ready=[&](const EndpointInfo& info){
        open_started=std::chrono::steady_clock::now();const bool ready=audio::output_available() && present(info);open_checked=std::chrono::steady_clock::now();return ready;};
    const auto foreign_method=[&](std::uint64_t object,unsigned slot){
        if(!object)throw PointerError{};
        const auto table=memory.load(GuestAddress{object},bits),target=memory.load(GuestAddress{table+slot*unit},bits);
        if(!handles(GuestAddress{target}))memory.check(GuestAddress{target},1,Access::Execute);
        return target;
    };
    const auto callback=[&](std::uint64_t object,unsigned slot,std::vector<std::uint64_t> values){
        callbacks.push_back({foreign_method(object,slot),std::move(values)});
    };
    const auto notify=[&](const std::shared_ptr<Session>& session,unsigned slot,const std::vector<std::uint64_t>& values,std::uint32_t floating=0){
        if(!session->controls)return;
        // 先固定整批 listener 引用，再開始通知，避免重入改變後續 callback 的生命週期。
        for(const auto p:session->notifications)callback(p,1,{p});
        for(const auto p:session->notifications){std::vector<std::uint64_t> args{p};args.insert(args.end(),values.begin(),values.end());callback(p,slot,std::move(args));callbacks.back().floating_arguments=floating;}
        for(const auto p:session->notifications)callback(p,2,{p});
    };
    const auto update_session=[&](const std::shared_ptr<Session>& session){
        if(!session)return;
        std::uint32_t next=2;
        std::erase_if(session->streams,[](const auto& stream){return stream.expired();});
        for(const auto& weak:session->streams)if(const auto stream=weak.lock();stream && stream->initialized && !stream->closed){
            if(stream->started){next=1;break;}next=0;
        }
        if(next!=session->state){notify(session,8,{next});session->state=next;}
    };
    std::uint64_t result=0;
    try{
        if(name=="DllCanUnloadNow")result=bridge.objects.empty() && !bridge.locks?0:1;
        else if(name=="ActivateAudioInterfaceAsync"){
            out(4);if(!arg(0) || !arg(3))throw PointerError{};
            const auto iid=guid(arg(1));auto path=read_utf16(memory,GuestAddress{arg(0)},32768);
            for(auto& c:path)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c-u'A'+u'a');
            const bool params=!accepted_activation_params(memory,arg(2),x86_,iid==interfaces[SpatialClient]);
            (void)foreign_method(arg(3),2);(void)foreign_method(arg(3),3);callback(arg(3),1,{arg(3)});
            const auto p=make(Activation);auto operation=bridge.objects.at(p).object;
            try{
                // 預設介面路徑跟隨系統預設輸出；端點 ID 綁定該 Core Audio 裝置。
                const bool follows_default=path==legacy_device_id || path==u"{e6327cad-dcec-4949-ae8a-991e976a79d2}";const auto target=find_endpoint(path);
                if(!target)operation->activation_result=0x80070490U;
                else if(iid!=interfaces[Client] && iid!=interfaces[Client2] && iid!=interfaces[SpatialClient])operation->activation_result=no_interface;
                else if(params)operation->activation_result=invalid;
                else if(!audio::output_available())operation->activation_result=0x88890004U;
                else if(iid==interfaces[SpatialClient])operation->activated=make_spatial_client(*target);
                else operation->activated=make_client(iid==interfaces[Client2]?Client2:Client,follows_default?std::string{}:target->device.uid);
                // caller 與 worker 各持一份 operation；先完成 handler AddRef 才喚醒 worker。
                callbacks.reserve(3);
                const auto worker=create_guest_thread(state,memory,resolve("internal-wasapi","ActivateWorker").value,p,65536,4);
                if(!worker)throw std::bad_alloc{};
                operation->refs=2;operation->handler=arg(3);
                callbacks.push_back({resolve("kernel32.dll","ResumeThread").value,{worker}});
                callbacks.push_back({resolve("kernel32.dll","CloseHandle").value,{worker}});
                put(arg(4),p,bits);
            }catch(...){
                if(operation->activated){auto client_object=bridge.objects.at(operation->activated).object;for(const auto& [k,ptr]:client_object->pointers){(void)k;bridge.objects.erase(ptr);(void)free_heap(memory,ptr,state);}}
                bridge.objects.erase(p);(void)free_heap(memory,p,state);throw;
            }
        }
        else if(name=="CoCreateInstance" || name=="CoGetClassObject" || name=="DllGetClassObject"){
            const bool dll=name=="DllGetClassObject",factory_object=name!="CoCreateInstance";const unsigned output=dll?2:4;out(output);
            const auto cls=guid(arg(0)),iid=guid(arg(dll?1:3));
            if(dll && (service.family=="audioses.dll" || cls!=wasapi::clsid))result=0x80040111U;
            else if(cls!=wasapi::clsid)result=0x80040154U;
            else if(!dll && !(d(factory_object?1:2)&1U))result=0x80040154U;
            else if(!factory_object && arg(1))result=0x80040110U;
            else if(!factory_object && (!gui_.com_initializations.contains(threads_.current) || gui_.com_initializations.at(threads_.current)<16))result=0x800401f0U;
            else if(iid!=unknown && iid!=interfaces[factory_object?Factory:Enumerator])result=no_interface;
            else put(arg(output),make(factory_object?Factory:Enumerator),bits);
        }else{
            const auto found=bridge.objects.find(arg(0));if(found==bridge.objects.end())throw PointerError{};
            auto object=found->second.object;const auto kind=found->second.kind;
            if(kind==Activation && name=="ActivateWorker"){
                // 完成通知在實際 MTA guest worker 執行；不能在呼叫端同步重入冒充非同步。
                callbacks.push_back({resolve("ole32.dll","CoInitializeEx").value,{0,0}});
                callbacks.push_back({resolve("internal-wasapi","ActivateReady").value,{arg(0)}});
                callback(object->handler,3,{object->handler,arg(0)});
                callback(arg(0),2,{arg(0)});
                callbacks.push_back({resolve("ole32.dll","CoUninitialize").value,{}});
            }else if(kind==Activation && name=="ActivateReady")object->ready=true;
            else if(name=="QueryInterface"){
                out(2);const auto iid=guid(arg(1));std::uint64_t p=0;
                if(iid==unknown || iid==interfaces[object->canonical])p=object->pointers.at(object->canonical);
                else if(iid==interfaces[kind])p=arg(0);
                else if(object->canonical==Device && iid==interfaces[Endpoint])p=create(object,Endpoint);
                else if(object->canonical==Client && iid==interfaces[Client2])p=create(object,Client2);
                else if((object->canonical==SpatialStream && iid==spatial_stream_base) || (object->canonical==SpatialObject && iid==spatial_object_base))
                    p=object->pointers.at(object->canonical);
                if(p){if(object->refs==UINT32_MAX)throw std::bad_alloc{};++object->refs;put(arg(2),p,bits);}else result=no_interface;
            }else if(name=="AddRef"){if(object->refs==UINT32_MAX)throw std::bad_alloc{};result=++object->refs;}
            else if(name=="Release"){
                result=--object->refs;if(!result){
                    if(object->canonical==Activation){if(object->activated)callback(object->activated,2,{object->activated});if(object->handler)callback(object->handler,2,{object->handler});}
                    for(const auto& [k,p]:object->pointers){(void)k;bridge.objects.erase(p);(void)free_heap(memory,p,state);}
                    if(object->canonical==SessionControl && !--object->session->controls){object->session->display.clear();object->session->icon.clear();}
                    // 釋放 ISpatialAudioObject 即撤銷該物件；釋放串流則停止輸出、撤銷全部物件並歸還通知物件。
                    if(object->canonical==SpatialObject && object->voice){
                        object->voice->active=false;
                        if(object->render)std::erase(object->render->voices,object->voice);
                        if(object->voice->buffer){(void)free_heap(memory,object->voice->buffer,state);object->voice->buffer=0;}
                    }
                    if(object->canonical==SpatialStream && object->stream && object->stream->spatial){
                        auto& spatial_state=*object->stream->spatial;spatial_state.destroyed=true;spatial_state.updating=false;
                        for(const auto& voice:spatial_state.voices)voice->active=false;
                        spatial_state.voices.clear();
                        {std::lock_guard lock(object->stream->pcm->mutex);object->stream->started=false;object->stream->pcm->playing=false;}
                        if(spatial_state.notify){callback(spatial_state.notify,2,{spatial_state.notify});spatial_state.notify=0;}
                    }
                    if(object->owned){(void)free_heap(memory,object->owned,state);object->owned=0;}
                    if(object->stream && object->stream.use_count()==1){
                        auto& stream=*object->stream;stream.closed=true;audio::retire_output(std::move(stream.output));
                        if(stream.data)(void)free_heap(memory,stream.data,state);update_session(stream.session);
                    }
                }
            }else if(kind==Activation && name=="O_GetActivateResult"){
                check(arg(1),4);out(2);
                if(!object->ready)result=0x8000000eU;
                else {put(arg(1),object->activation_result);if(object->activated){auto activated=bridge.objects.at(object->activated).object;if(activated->refs==UINT32_MAX)throw std::bad_alloc{};++activated->refs;put(arg(2),object->activated,bits);}}
            }else if(kind==SimpleVolume){
                auto& session=*object->session;
                if(name=="SV_GetMasterVolume")put(arg(1),std::bit_cast<std::uint32_t>(session.volume));
                else if(name=="SV_GetMute")put(arg(1),session.muted);
                else if(name=="SV_SetMasterVolume" || name=="SV_SetMute"){
                    float gain=session.volume;
                    bool muted=session.muted;
                    if(name=="SV_SetMute")muted=d(1)!=0;
                    else{
                        auto word=d(1);
                        if(!x86_){word=0;for(unsigned b=0;b<4;++b)word|=static_cast<std::uint32_t>(state.xmm[1][b])<<(8*b);}
                        gain=std::bit_cast<float>(word);
                        if(!std::isfinite(gain) || gain<0 || gain>1)result=invalid;
                    }
                    if(!result && (gain!=session.volume || muted!=session.muted)){
                        if(session.controls && !session.notifications.empty()){
                            if(arg(2)){
                                const auto context=guid(arg(2));
                                event_data=allocate_heap(memory,16);if(!event_data)throw std::bad_alloc{};
                                memory.write(GuestAddress{event_data},context);
                            }
                            notify(object->session,5,{std::bit_cast<std::uint32_t>(gain),muted,event_data},2U);
                        }
                        session.volume=gain;session.muted=muted;
                        for(const auto& weak:session.streams)if(const auto stream=weak.lock();stream && !stream->closed){
                            std::lock_guard lock(stream->pcm->mutex);
                            apply_stream_volume(*stream);
                        }
                    }
                }else result=invalid;
            }else if(kind==SessionControl){
                auto& session=*object->session;
                if(name=="S_GetState")put(arg(1),session.state);
                else if(name=="S_GetDisplayName" || name=="S_GetIconPath"){out(1);put(arg(1),text(name=="S_GetDisplayName"?session.display:session.icon),bits);}
                else if(name=="S_GetGroupingParam"){check(arg(1),16);memory.write(GuestAddress{arg(1)},session.grouping);}
                else if(name=="S_SetDisplayName" || name=="S_SetIconPath"){
                    if(!arg(1))throw PointerError{};
                    auto value=read_utf16(memory,GuestAddress{arg(1)});const auto context=arg(2)?guid(arg(2)):Guid{};
                    auto& current=name=="S_SetDisplayName"?session.display:session.icon;
                    if(value!=current){
                        if(session.controls && !session.notifications.empty()){
                            const auto bytes=utf16_bytes(value);event_data=allocate_heap(memory,16+bytes.size());if(!event_data)throw std::bad_alloc{};
                            memory.write(GuestAddress{event_data},context);memory.write(GuestAddress{event_data+16},bytes);
                            notify(object->session,name=="S_SetDisplayName"?3:4,{event_data+16,arg(2)?event_data:0});
                        }
                        current=std::move(value);
                    }
                }else if(name=="S_SetGroupingParam"){
                    const auto value=guid(arg(1)),context=arg(2)?guid(arg(2)):Guid{};
                    if(value!=session.grouping){
                        if(session.controls && !session.notifications.empty()){
                            event_data=allocate_heap(memory,32);if(!event_data)throw std::bad_alloc{};
                            memory.write(GuestAddress{event_data},value);memory.write(GuestAddress{event_data+16},context);
                            notify(object->session,7,{event_data,arg(2)?event_data+16:0});
                        }
                        session.grouping=value;
                    }
                }else if(name=="S_Register" || name=="S_Unregister"){
                    const auto listener=arg(1);if(!listener)throw PointerError{};
                    if(name=="S_Register"){
                        if(!session.notifications.contains(listener)){callback(listener,1,{listener});session.notifications.insert(listener);}
                    }else if(!session.notifications.contains(listener))result=0x80070490U;
                    else {callback(listener,2,{listener});session.notifications.erase(listener);}
                }else result=invalid;
            }else if(kind==Factory){
                if(name=="F_CreateInstance"){out(3);if(arg(1))result=0x80040110U;else if(guid(arg(2))!=unknown && guid(arg(2))!=interfaces[Enumerator])result=no_interface;else put(arg(3),make(Enumerator),bits);}
                else if(name=="F_LockServer"){if(d(1)){if(bridge.locks==UINT32_MAX)result=invalid;else ++bridge.locks;}else if(bridge.locks)--bridge.locks;else result=invalid;}
                else result=invalid;
            }else if(kind==Enumerator){
                if(name=="E_EnumAudioEndpoints"){out(3);if(d(1)>2 || !d(2) || (d(2)&~15U))result=invalid;else {
                    auto list=std::make_shared<Object>();list->canonical=Collection;if(d(1)!=1 && (d(2)&1))list->items=render_endpoints();
                    list->count=static_cast<unsigned>(list->items.size());put(arg(3),create(list,Collection),bits);}}
                else if(name=="E_GetDefaultAudioEndpoint"){out(3);if(d(1)>1 || d(2)>2)result=invalid;else {const auto list=d(1)?std::vector<EndpointInfo>{}:render_endpoints();
                    if(list.empty() || !list.front().device.default_output)result=0x80070490U;else put(arg(3),make_device(list.front()),bits);}}
                else if(name=="E_GetDevice"){out(2);if(!arg(1))throw PointerError{};const auto target=find_endpoint(read_utf16(memory,GuestAddress{arg(1)},256));if(!target)result=0x80070490U;else put(arg(2),make_device(*target),bits);}
                else if(name=="E_Register"){if(!arg(1))throw PointerError{};memory.check(GuestAddress{arg(1)},unit,Access::Read);object->notifications.insert(arg(1));}
                else if(name=="E_Unregister"){if(!arg(1))throw PointerError{};if(!object->notifications.erase(arg(1)))result=0x80070490U;}
                else result=invalid;
            }else if(kind==Collection){
                if(name=="D_GetCount")put(arg(1),object->count);
                else if(name=="D_Item"){out(2);if(d(1)>=object->count)result=invalid;else put(arg(2),make_device(object->items[d(1)]),bits);}else result=invalid;
            }else if(kind==Device || kind==Endpoint){
                if(name=="D_GetDataFlow" && kind==Endpoint)put(arg(1),0);
                else if(name=="D_GetId"){out(1);put(arg(1),text(object->endpoint->id),bits);}
                else if(name=="D_GetState")put(arg(1),present(*object->endpoint)?1U:4U); // DEVICE_STATE_ACTIVE／NOTPRESENT
                else if(name=="D_OpenPropertyStore"){out(2);if(d(1)!=0)result=0x80070005U;else {auto store=std::make_shared<Object>();store->canonical=Properties;store->endpoint=object->endpoint;put(arg(2),create(store,Properties),bits);}}
                else if(name=="D_Activate"){out(4);const auto iid=guid(arg(1));if(!(d(2)&1U))result=invalid;else if(!accepted_activation_params(memory,arg(3),x86_,iid==interfaces[SpatialClient]))result=0x80004001U;else if(iid!=interfaces[Client] && iid!=interfaces[Client2] && iid!=interfaces[SpatialClient])result=no_interface;else if(!audio::output_available() || !present(*object->endpoint))result=0x88890004U;
                    else if(iid==interfaces[SpatialClient])put(arg(4),make_spatial_client(*object->endpoint),bits);
                    else put(arg(4),make_client(iid==interfaces[Client2]?Client2:Client,object->endpoint->device.uid),bits);}
                else result=invalid;
            }else if(kind==Properties){
                if(name=="P_GetCount")put(arg(1),std::size(property_keys));
                else if(name=="P_GetAt"){check(arg(2),20);if(d(1)>=std::size(property_keys))result=invalid;else {memory.write(GuestAddress{arg(2)},property_keys[d(1)].guid);put(arg(2)+16,property_keys[d(1)].pid);}}
                else if(name=="P_GetValue"){
                    if(!arg(1))throw PointerError{};check(arg(2),x86_?16:24);memory.write(GuestAddress{arg(2)},std::vector<std::uint8_t>(x86_?16:24));const auto key=guid(arg(1));const auto pid=memory.load(GuestAddress{arg(1)+16},32);
                    unsigned index=0;for(;index<std::size(property_keys);++index)if(key==property_keys[index].guid && pid==property_keys[index].pid)break;
                    const auto& info=*object->endpoint;const auto adapter=info.device.manufacturer.empty()?info.device.name:info.device.manufacturer;
                    if(index==0 || index==4){put(arg(2),31,16);put(arg(2)+8,text(info.device.name.empty()?u"Core Audio":info.device.name),bits);}
                    else if(index==3){put(arg(2),31,16);put(arg(2)+8,text(u"SWD\\MMDEVAPI\\"+info.id),bits);}
                    else if(index==6){put(arg(2),31,16);put(arg(2)+8,text(info.guid_text),bits);}
                    else if(index==7){put(arg(2),31,16);put(arg(2)+8,text(adapter),bits);}
                    else if(index==5){put(arg(2),19,16);put(arg(2)+8,form_factor(info.device.transport));}
                    else if(index==1){put(arg(2),19,16);put(arg(2)+8,audio::environment_enabled()?audio::channel_mask(8):(info.device.output_channels==1?4U:3U));}
                    else if(index==2){const auto bytes=mix();const auto data=allocation(bytes);put(arg(2),65,16);put(arg(2)+8,bytes.size());put(arg(2)+8+unit,data,bits);}
                }else if(name=="P_SetValue" || name=="P_Commit")result=0x80070005U;else result=invalid;
            }else if(kind==SpatialClient){
                const auto& info=*object->endpoint;
                if(name=="SC_GetStaticObjectPosition"){
                    check(arg(2),4);check(arg(3),4);check(arg(4),4);
                    if(!spatial_static_type(d(1)))result=invalid;
                    else {const auto p=spatial_static_position(d(1));put(arg(2),std::bit_cast<std::uint32_t>(p.x));put(arg(3),std::bit_cast<std::uint32_t>(p.y));put(arg(4),std::bit_cast<std::uint32_t>(p.z));}
                }
                // 端點本身的靜態聲道與 PKEY_AudioEndpoint_PhysicalSpeakers 一致：單聲道＝中置、立體聲＝前左右、環境音效開啟時 7.1。
                else if(name=="SC_GetNativeStaticObjectTypeMask")put(arg(1),audio::environment_enabled()?0x1feU:(info.device.output_channels==1?0x8U:0x6U));
                else if(name=="SC_GetMaxDynamicObjectCount")put(arg(1),spatial_dynamic_objects());
                else if(name=="SC_GetSupportedAudioObjectFormatEnumerator"){
                    out(1);
                    std::vector<std::uint8_t> bytes(18);
                    const auto store=[&](unsigned at,std::uint32_t value,unsigned count){for(unsigned i=0;i<count;++i)bytes[at+i]=static_cast<std::uint8_t>(value>>(8*i));};
                    store(0,3,2);store(2,1,2);store(4,spatial_rate,4);store(8,spatial_rate*4,4);store(12,4,2);store(14,32,2);
                    auto enumerator_object=std::make_shared<Object>();enumerator_object->canonical=FormatEnumerator;enumerator_object->owned=allocation(bytes);
                    try{put(arg(1),create(enumerator_object,FormatEnumerator),bits);}catch(...){(void)free_heap(memory,enumerator_object->owned,state);throw;}
                }
                else if(name=="SC_GetMaxFrameCount"){check(arg(2),4);if(!object_format(arg(1)))result=unsupported_format;else put(arg(2),static_cast<std::uint32_t>(frames_at(1,spatial_rate)));}
                else if(name=="SC_IsAudioObjectFormatSupported"){if(!object_format(arg(1)))result=unsupported_format;}
                else if(name=="SC_IsSpatialAudioStreamAvailable"){const auto iid=guid(arg(1));if(iid!=interfaces[SpatialStream] && iid!=spatial_stream_base)result=spatial_stream_not_available;}
                else if(name=="SC_ActivateSpatialAudioStream"){
                    out(3);if(!arg(1))throw PointerError{};
                    const auto iid=guid(arg(2));
                    // PROPVARIANT（VT_BLOB）包住 SpatialAudioObjectRenderStreamActivationParams；Params2 在尾端多一個 Options。
                    const auto vt=memory.load(GuestAddress{arg(1)},16);
                    const auto size=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(1)+8},32));
                    const auto blob=memory.load(GuestAddress{arg(1)+8+unit},bits);
                    const std::uint32_t base=x86_?28U:40U;
                    if(iid!=interfaces[SpatialStream] && iid!=spatial_stream_base)result=no_interface;
                    else if(vt!=65 || !blob || (size!=base && size!=base+unit))result=invalid;
                    else {
                        memory.check(GuestAddress{blob},size,Access::Read);
                        const auto field=[&](unsigned offset,unsigned width){return memory.load(GuestAddress{blob+offset},static_cast<std::uint8_t>(width));};
                        const auto format_pointer=field(0,bits);
                        const auto mask=static_cast<std::uint32_t>(field(unit,32)),min_dynamic=static_cast<std::uint32_t>(field(unit+4,32)),
                            max_dynamic=static_cast<std::uint32_t>(field(unit+8,32)),category=static_cast<std::uint32_t>(field(unit+12,32));
                        const auto event_handle=field(unit+16,bits),notify_object=field(2*unit+16,bits);
                        const auto options=size>base?static_cast<std::uint32_t>(field(base,32)):0U;
                        const auto event=runtime_.wait_objects.find(event_handle);
                        if(!format_pointer)result=invalid;
                        else if(!object_format(format_pointer))result=unsupported_format;
                        else if((mask&~spatial_static_types) || (!mask && !max_dynamic) || min_dynamic>max_dynamic || category>14 || (options&~1U))result=invalid;
                        else if(event==runtime_.wait_objects.end() || event->second.kind!=WaitObject::Kind::Event || !(event->second.access&2U))result=invalid;
                        else if(options)result=0x88890022U; // 共用 PCM 路徑沒有硬體 offload
                        else if(min_dynamic>spatial_dynamic_objects())result=spatial_no_more_objects;
                        else if(!endpoint_ready(*object->endpoint))result=0x88890004U;
                        else {
                            if(notify_object)(void)foreign_method(notify_object,3);
                            auto stream_object=std::make_shared<Object>();stream_object->canonical=SpatialStream;stream_object->stream=std::make_shared<Stream>();
                            auto& s=*stream_object->stream;auto& pcm=*s.pcm;s.device=info.device.uid;
                            auto spatial_state=std::make_shared<SpatialRender>();
                            spatial_state->static_mask=mask;spatial_state->max_dynamic=std::min(max_dynamic,spatial_dynamic_objects());spatial_state->category=category;
                            spatial_state->frames=static_cast<std::uint32_t>(frames_at(1,spatial_rate));
                            s.spatial=spatial_state;
                            (void)mapping_session();
                            pcm.progress_notify=[wake=mapping_wake()]() noexcept {if(wake)wake->notify();};
                            {
                                std::lock_guard lock(pcm.mutex);
                                pcm.channels=2;pcm.channel_mask=3;pcm.bits=32;pcm.floating=true;pcm.rate=pcm.frequency=spatial_rate;pcm.streaming=true;
                                const auto output_start=std::chrono::steady_clock::now();
                                try{s.output=audio::open_output(s.pcm,s.device);}catch(const std::runtime_error&){result=0x8889000fU;}
                                open_output_done=std::chrono::steady_clock::now();open_output_start=output_start;
                                if(!result){
                                    s.format=PcmWaveFormat{2,spatial_rate,32,8,true,3,32};
                                    s.capacity=static_cast<std::uint32_t>(frames_at(wasapi_min_periods(),spatial_rate));
                                    s.event=event_handle;s.flags=0x40000U;s.category=category;s.initialized=true;s.observed_frames=pcm.rendered_frames;
                                    apply_stream_volume(s);
                                }
                            }
                            if(!result){
                                put(arg(3),create(stream_object,SpatialStream),bits);
                                if(notify_object){callback(notify_object,1,{notify_object});spatial_state->notify=notify_object;}
                                trace_audio_event("spatial_initialize",&s,spatial_rate);
                                if(trace_audio_open()){const auto done=std::chrono::steady_clock::now();
                                    std::fprintf(stderr,"[audio-open] kind=spatial check_ms=%.3f prepare_ms=%.3f open_ms=%.3f finish_ms=%.3f total_ms=%.3f\n",
                                        elapsed_ms(open_started,open_checked),elapsed_ms(open_checked,open_output_start),elapsed_ms(open_output_start,open_output_done),
                                        elapsed_ms(open_output_done,done),elapsed_ms(open_started,done));}
                                if(audio_stats_enabled())std::fprintf(stderr,"spatial_init pid=%d stream=%p static_mask=0x%x max_dynamic=%u category=%u capacity=%u\n",
                                    static_cast<int>(::getpid()),static_cast<const void*>(&s),mask,spatial_state->max_dynamic,category,s.capacity);
                            }
                        }
                    }
                }else result=invalid;
            }else if(kind==FormatEnumerator){
                if(name=="SF_GetCount")put(arg(1),1);
                else if(name=="SF_GetFormat"){out(2);if(d(1))result=invalid;else put(arg(2),object->owned,bits);} // 列舉器持有，呼叫端不釋放
                else result=invalid;
            }else if(kind==SpatialStream){
                auto& s=*object->stream;auto& spatial_state=*s.spatial;auto& pcm=*s.pcm;std::lock_guard lock(pcm.mutex);advance(s);
                if(name=="SS_GetAvailableDynamicObjectCount")put(arg(1),spatial_state.available());
                else if(name=="SS_GetService"){out(2);if(guid(arg(1))==interfaces[Clock])put(arg(2),make(Clock,object->stream),bits);else result=no_interface;}
                else if(name=="SS_Start"){
                    // 開始即要求第一個週期的資料；之後依實際播放量每 10 ms 通知一次。
                    if(s.started)result=not_stopped;
                    else {s.started=true;pcm.playing=true;s.observed_frames=pcm.rendered_frames;s.event_origin_frames=s.clock_frames;s.event_periods=0;
                        signal_stream(s,runtime_);trace_audio_event("spatial_start",&s);}
                }else if(name=="SS_Stop"){
                    if(!s.started)result=1;
                    else {
                        s.started=false;pcm.playing=false;trace_audio_event("spatial_stop",&s,static_cast<std::uint32_t>(s.clock_frames));
                        if(const auto trace=std::getenv("X64ARM_TRACE_AUDIO");trace && std::string_view(trace)=="1")
                            std::cerr<<"spatial_output frames="<<s.clock_frames<<" peak_left="<<pcm.rendered_left_peak<<" peak_right="<<pcm.rendered_right_peak<<'\n';
                    }
                }else if(name=="SS_Reset"){
                    // 清掉未播放資料、時鐘歸零，並撤銷全部作用中的物件。
                    if(s.started)result=spatial_stream_not_stopped;else if(spatial_state.updating)result=spatial_out_of_order;
                    else {pcm.pcm.clear();pcm.cursor=0;s.clock_frames=s.event_origin_frames=s.event_periods=0;for(const auto& voice:spatial_state.voices)voice->active=false;spatial_state.voices.clear();}
                }else if(name=="SS_BeginUpdatingAudioObjects"){
                    check(arg(1),4);check(arg(2),4);
                    if(spatial_state.updating)result=spatial_out_of_order;
                    else {spatial_state.updating=true;++spatial_state.pass;put(arg(1),spatial_state.available());put(arg(2),spatial_state.frames);}
                }else if(name=="SS_EndUpdatingAudioObjects"){
                    if(!spatial_state.updating)result=spatial_out_of_order;
                    else {
                        // 本週期取過緩衝的物件依位置與音量混成立體聲；沒取緩衝的物件本週期靜音。設定結束的物件只取到指定 frame，之後撤銷。
                        const auto frames=spatial_state.frames;
                        std::vector<float> mixed(static_cast<std::size_t>(frames)*2,0.0F);
                        std::vector<std::uint8_t> samples(static_cast<std::size_t>(frames)*4);
                        for(auto it=spatial_state.voices.begin();it!=spatial_state.voices.end();){
                            auto& voice=**it;
                            if(voice.written_pass==spatial_state.pass && voice.volume>0){
                                memory.read(GuestAddress{voice.buffer},samples);
                                const auto [left,right]=spatial_stereo(voice.type==1?voice.position:spatial_static_position(voice.type));
                                const float gain_left=left*voice.volume,gain_right=right*voice.volume;
                                const auto limit=voice.end_pass==spatial_state.pass?std::min(voice.end_frames,frames):frames;
                                for(std::uint32_t f=0;f<limit;++f){
                                    float sample;std::memcpy(&sample,samples.data()+f*4,4);
                                    if(!std::isfinite(sample))continue;
                                    mixed[f*2]+=sample*gain_left;mixed[f*2+1]+=sample*gain_right;
                                }
                            }
                            if(voice.end_pass==spatial_state.pass){voice.active=false;it=spatial_state.voices.erase(it);}else ++it;
                        }
                        spatial_state.updating=false;
                        const auto old_size=pcm.pcm.size();
                        pcm.pcm.resize(old_size+mixed.size()*4);
                        std::memcpy(pcm.pcm.data()+old_size,mixed.data(),mixed.size()*4);
                        // 不等事件連續提交時只保留最近的資料，延遲不超過佇列容量再多一個週期。
                        const std::size_t frame_bytes=pcm.frame_bytes(),queued=pcm.pcm.size()/frame_bytes,limit=static_cast<std::size_t>(s.capacity)+frames;
                        if(queued>limit)pcm.pcm.erase(pcm.pcm.begin(),pcm.pcm.begin()+static_cast<std::ptrdiff_t>((queued-limit)*frame_bytes));
                        // 佇列還放得下完整週期就追加通知，開始後很快填到與共用模式串流相同的緩衝深度。
                        if(s.started && pcm.pcm.size()/frame_bytes+frames<=s.capacity)signal_stream(s,runtime_,true);
                    }
                }else if(name=="SS_ActivateSpatialAudioObject"){
                    out(2);const auto type=d(1);
                    if(type!=1 && !spatial_static_type(type))result=invalid;
                    else if(type==1 && !spatial_state.available())result=spatial_no_more_objects;
                    else if(type!=1 && !(spatial_state.static_mask&type))result=spatial_static_not_available;
                    else if(type!=1 && std::any_of(spatial_state.voices.begin(),spatial_state.voices.end(),[&](const auto& v){return v->type==type;}))result=spatial_already_active;
                    else {
                        auto voice=std::make_shared<SpatialVoice>();voice->type=type;
                        voice->buffer=allocate_heap(memory,static_cast<std::size_t>(spatial_state.frames)*4);if(!voice->buffer)throw std::bad_alloc{};
                        auto voice_object=std::make_shared<Object>();voice_object->canonical=SpatialObject;voice_object->voice=voice;voice_object->render=s.spatial;
                        try{put(arg(2),create(voice_object,SpatialObject),bits);}catch(...){(void)free_heap(memory,voice->buffer,state);throw;}
                        spatial_state.voices.push_back(std::move(voice));
                    }
                }else result=invalid;
            }else if(kind==SpatialObject){
                auto& voice=*object->voice;auto& spatial_state=*object->render;
                if(name=="SO_IsActive")put(arg(1),voice.active && !spatial_state.destroyed?1U:0U);
                else if(name=="SO_GetAudioObjectType")put(arg(1),voice.type);
                else if(spatial_state.destroyed)result=spatial_destroyed;
                else if(!voice.active)result=spatial_invalidated;
                // 緩衝、結束、位置與音量都只能在 Begin／EndUpdatingAudioObjects 之間設定；位置與音量延續到之後的週期。
                else if(!spatial_state.updating)result=spatial_out_of_order;
                else if(name=="SO_GetBuffer"){
                    out(1);check(arg(2),4);
                    memory.fill(GuestAddress{voice.buffer},0,static_cast<std::size_t>(spatial_state.frames)*4);
                    voice.written_pass=spatial_state.pass;put(arg(1),voice.buffer,bits);put(arg(2),spatial_state.frames*4);
                }else if(name=="SO_SetEndOfStream"){if(d(1)>spatial_state.frames)result=invalid;else {voice.end_frames=d(1);voice.end_pass=spatial_state.pass;}}
                else if(name=="SO_SetPosition"){
                    const SpatialPosition position{float_arg(1),float_arg(2),float_arg(3)};
                    if(voice.type!=1)result=spatial_property_not_supported;
                    else if(!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z))result=invalid;
                    else voice.position=position;
                }else if(name=="SO_SetVolume"){const auto level=float_arg(1);if(!std::isfinite(level) || level<0 || level>1)result=invalid;else voice.volume=level;}
                else result=invalid;
            }else if(object->stream && std::any_of(methods(kind).begin(),methods(kind).end(),[&](const auto& method){return method.name==name;})){
                auto& s=*object->stream;auto& pcm=*s.pcm;std::lock_guard lock(pcm.mutex);advance(s);
                if(name=="A_GetMixFormat"){out(1);put(arg(1),allocation(mix()),bits);}
                else if(name=="A_IsOffloadCapable"){check(arg(2),4);if(d(1)>14)result=invalid;else put(arg(2),0);}
                else if(name=="A_SetClientProperties"){
                    if(!arg(1))throw PointerError{};
                    const auto size=memory.load(GuestAddress{arg(1)},32);
                    if(size!=12 && size!=16)result=invalid;
                    else{
                        const auto offload=memory.load(GuestAddress{arg(1)+4},32),category=memory.load(GuestAddress{arg(1)+8},32);
                        const auto options=size==16?memory.load(GuestAddress{arg(1)+12},32):0;
                        if(s.initialized)result=already_initialized;
                        else if(category>14 || (options&~UINT64_C(3)))result=invalid;
                        else if(offload)result=0x88890022U; // Core Audio 共用 PCM 路徑沒有硬體 offload。
                        else{s.category=static_cast<std::uint32_t>(category);s.options=static_cast<std::uint32_t>(options);}
                    }
                }else if(name=="A_GetBufferSizeLimits"){
                    check(arg(3),8);check(arg(4),8);
                    if(!format(arg(1)))result=unsupported_format;
                    else{put(arg(3),100000,64);put(arg(4),20000000,64);}
                }
                else if(name=="A_GetDevicePeriod"){if(!arg(1) && !arg(2))throw PointerError{};if(arg(1))check(arg(1),8);if(arg(2))check(arg(2),8);if(arg(1))put(arg(1),100000,64);if(arg(2))put(arg(2),100000,64);}
                else if(name=="A_IsFormatSupported"){
                    if(arg(3))out(3);if(d(1)>1)result=invalid;else if(d(1))result=exclusive_denied;else if(!arg(3))throw PointerError{};else if(!format(arg(2))){put(arg(3),allocation(mix()),bits);result=1;}
                }else if(name=="A_Initialize"){
                    if(s.initialized)result=already_initialized;else if(d(1)>1)result=invalid;else if(d(1))result=exclusive_denied;
                    else if((d(2)&~supported_stream_flags) || static_cast<std::int64_t>(arg(4))<0 || static_cast<std::int64_t>(arg(3))<0)result=invalid;
                    // 共用模式由音訊引擎週期驅動：hnsPeriodicity 可為 0 或不小於引擎週期（GetDevicePeriod 回報的
                    // 10 ms；FMOD 等函式庫會原樣傳回），較短週期只在獨佔模式有效。
                    else if(arg(4) && arg(4)<100000)result=0x88890020U;
                    else if(const auto f=format(arg(5));!f)result=unsupported_format;
                    else if(arg(3)>UINT64_C(20000000))result=too_large;
                    else {
                        const auto session_id=arg(6)?guid(arg(6)):Guid{};
                        std::erase_if(bridge.sessions,[](const auto& item){return item.second.expired();});
                        auto& weak=bridge.sessions[session_id];auto session=weak.lock();
                        if(!session){session=std::make_shared<Session>();weak=session;}
                        session->streams.reserve(session->streams.size()+1);
                        // 單一共用佇列須同時容納正在播放與等待客體補回的週期。
                        // 一個週期的容量會在通知時剛好歸零，任何合法的喚醒／填充延遲都產生缺口。
                        // 依引擎處理週期決定最小容量，較大的客體要求仍完整保留。
                        // Core Audio 每次 callback 拉的量大於一個週期（44.1 kHz 約 470 frames），兩個週期拉完只剩 412 frames，
                        // 客體補資料晚過約 21 ms 就缺 58 frames 的整數倍（DQ3 實測）；預設三個週期，可容忍約 32 ms。
                        const auto frames=std::max<std::uint64_t>(frames_at(wasapi_min_periods(),f->rate),(arg(3)*f->rate+9999999)/10000000);
                        // 輸出建構時就可能開始 callback；先由協調者準備 namespace 並固定持有通知來源。
                        // 原生 callback 只通知排程器重查音訊時鐘，不存取客體或建立共享資源。
                        (void)mapping_session();
                        pcm.progress_notify=[wake=mapping_wake()]() noexcept {if(wake)wake->notify();};
                        const auto data=allocate_heap(memory,frames*f->align);if(!data)throw std::bad_alloc{};
                        const auto output_start=std::chrono::steady_clock::now();
                        try{pcm.channels=f->channels;pcm.channel_mask=f->channel_mask;pcm.bits=f->bits;pcm.floating=f->floating;pcm.rate=pcm.frequency=f->rate;pcm.streaming=true;s.output=audio::open_output(s.pcm,s.device);}catch(const std::runtime_error&){(void)free_heap(memory,data,state);result=0x8889000fU;}
                        if(trace_audio_open())std::fprintf(stderr,"[audio-open] kind=client rate=%u channels=%u open_ms=%.3f result=%#llx\n",static_cast<unsigned>(f->rate),static_cast<unsigned>(f->channels),
                            elapsed_ms(output_start,std::chrono::steady_clock::now()),static_cast<unsigned long long>(result));
                        if(!result){s.data=data;s.capacity=static_cast<std::uint32_t>(frames);s.format=*f;s.flags=d(2);s.initialized=true;s.observed_frames=pcm.rendered_frames;s.session=std::move(session);s.session->streams.push_back(object->stream);
                            apply_stream_volume(s);trace_audio_event("initialize",&s,f->rate);update_session(s.session);
                            if(audio_stats_enabled())std::fprintf(stderr,"wasapi_init pid=%d stream=%p rate=%u channels=%u bits=%u flags=0x%x requested_hns=%llu period_hns=%llu capacity=%u\n",
                                static_cast<int>(::getpid()),static_cast<const void*>(&s),f->rate,f->channels,f->bits,d(2),static_cast<unsigned long long>(arg(3)),
                                static_cast<unsigned long long>(arg(4)),s.capacity);}
                    }
                }else if(!s.initialized)result=not_initialized;
                else if(name=="A_GetBufferSize")put(arg(1),s.capacity);
                else if(name=="A_GetCurrentPadding")put(arg(1),wasapi_padding(s));
                else if(name=="A_GetStreamLatency")put(arg(1),(static_cast<std::uint64_t>(s.capacity)*10000000+s.format.rate-1)/s.format.rate,64);
                else if(name=="A_SetEventHandle"){
                    if(!(s.flags&0x40000U))result=0x88890011U;else if(s.started)result=not_stopped;else {const auto event=runtime_.wait_objects.find(arg(1));if(event==runtime_.wait_objects.end() || event->second.kind!=WaitObject::Kind::Event || !(event->second.access&2U))result=invalid;else s.event=arg(1);}
                }else if(name=="A_Start"){
                    if(s.started)result=not_stopped;else if((s.flags&0x40000U) && !s.event)result=0x88890014U;else {s.started=true;pcm.playing=true;s.observed_frames=pcm.rendered_frames;s.event_origin_frames=s.clock_frames;s.event_periods=0;update_session(s.session);trace_audio_event("start",&s);}
                }else if(name=="A_Stop"){
                    if(!s.started)result=1;else {
                        s.started=false;pcm.playing=false;
                        update_session(s.session);trace_audio_event("stop",&s,static_cast<std::uint32_t>(s.clock_frames));
                        if(const auto trace=std::getenv("X64ARM_TRACE_AUDIO");trace && std::string_view(trace)=="1")std::cerr<<"wasapi_output channels="<<s.format.channels<<" rate="<<s.format.rate<<" source_bits="<<s.format.bits<<" frames="<<s.clock_frames<<" peak_left="<<pcm.rendered_left_peak<<" peak_right="<<pcm.rendered_right_peak<<'\n';
                    }
                }
                else if(name=="A_Reset"){if(s.started)result=not_stopped;else if(s.locked)result=operation_pending;else {pcm.pcm.clear();pcm.cursor=0;s.clock_frames=s.event_origin_frames=s.event_periods=0;}}
                else if(name=="A_GetService"){
                    out(2);const auto iid=guid(arg(1));Kind service_kind=Factory;
                    for(Kind k:{Render,Clock,Volume,SessionControl,SimpleVolume,ClockAdjustment})if(iid==interfaces[k])service_kind=k;
                    // 取樣率調整只提供給以 RATEADJUST 初始化的串流。
                    if(service_kind==Factory || (service_kind==ClockAdjustment && !(s.flags&rate_adjust)))result=no_interface;
                    else if(service_kind==SessionControl || service_kind==SimpleVolume){
                        auto control=std::make_shared<Object>();control->canonical=service_kind;control->session=s.session;
                        const auto p=create(control,service_kind);if(service_kind==SessionControl)++s.session->controls;put(arg(2),p,bits);
                    }else put(arg(2),make(service_kind,object->stream),bits);
                }else if(name=="R_GetBuffer"){
                    out(2);if(s.locked)result=out_of_order;else if(d(1)>s.capacity-wasapi_padding(s))result=too_large;
                    else if(d(1)){s.locked=true;s.requested=d(1);put(arg(2),s.data,bits);}
                }else if(name=="R_ReleaseBuffer"){
                    if(d(2)&~2U)result=invalid;else if(!s.locked){if(d(1))result=out_of_order;}else if(d(1)>s.requested)result=invalid_size;
                    else {
                        const auto frames=d(1);std::vector<std::uint8_t> bytes(static_cast<std::size_t>(frames)*pcm.frame_bytes(),pcm.bits==8?128:0);
                        if(frames && !(d(2)&2U))memory.read(GuestAddress{s.data},bytes);
                        // 診斷：X64ARM_TRACE_AUDIO=start 時，程序第一次提交非靜音樣本就記錄一次宿主時間，
                        // 供不擷取畫面的啟動量測判定「開始播放」；未設定時不掃描樣本。
                        static const bool trace_first_audible=[] {const auto* trace=std::getenv("X64ARM_TRACE_AUDIO");
                            return trace && std::string_view(trace)=="start";}();
                        static bool first_audible_reported=false;
                        static bool first_buffer_reported=false;
                        if(!first_buffer_reported && frames){first_buffer_reported=true;trace_audio_event((d(2)&2U)?"first_buffer_silent_flag":"first_buffer",&s,frames);}
                        if(trace_first_audible && !first_audible_reported && frames && !(d(2)&2U)){
                            const std::uint8_t silent=pcm.bits==8?128:0;
                            if(std::any_of(bytes.begin(),bytes.end(),[&](std::uint8_t v){return v!=silent;})){
                                first_audible_reported=true;
                                const auto unix_us=std::chrono::duration_cast<std::chrono::microseconds>(
                                    std::chrono::system_clock::now().time_since_epoch()).count();
                                std::fprintf(stderr,"wasapi_first_audible unix_us=%lld pid=%d frames=%u\n",
                                    static_cast<long long>(unix_us),static_cast<int>(::getpid()),static_cast<unsigned>(frames));
                            }
                        }
                        pcm.pcm.insert(pcm.pcm.end(),bytes.begin(),bytes.end());s.locked=false;s.requested=0;
                        if(frames && s.started && s.event &&
                           s.capacity-wasapi_padding(s)>=frames_at(1,s.format.rate))
                            signal_stream(s,runtime_,true);
                        if(audio_stats_enabled() && frames){const auto now=std::chrono::steady_clock::now();if(s.started)s.stats.max_release_gap=std::max(s.stats.max_release_gap,elapsed_ms(s.stats.last_release,now));s.stats.last_release=now;++s.stats.releases;s.stats.frames+=frames;
                            const auto& thread=threads_.items.at(threads_.current);s.stats.thread=threads_.current;
                            s.stats.priority=thread.effective_priority(runtime_.process_priority_class,runtime_.process_background);s.stats.multimedia=thread.multimedia.handle!=0;s.stats.base_priority=thread.priority;
                            if(!(d(2)&2U)){
                                const auto sample_bytes=std::max(1U,pcm.bits/8U),sample_channels=std::max(1U,pcm.channels);
                                for(std::size_t frame=0;frame*sample_bytes*sample_channels+sample_bytes*sample_channels<=bytes.size();++frame){
                                    bool audible=false;
                                    for(unsigned c=0;c<sample_channels;++c){
                                        const auto* sample=bytes.data()+(frame*sample_channels+c)*sample_bytes;double value=0;
                                        if(pcm.floating && sample_bytes==4){float f;std::memcpy(&f,sample,4);value=std::abs(f);}
                                        else if(sample_bytes==2){std::int16_t v;std::memcpy(&v,sample,2);value=std::abs(v/32768.0);}
                                        else if(sample_bytes==4){std::int32_t v;std::memcpy(&v,sample,4);value=std::abs(v/2147483648.0);}
                                        else if(sample_bytes==1)value=std::abs((static_cast<int>(sample[0])-128)/128.0);
                                        if(value>0){audible=true;s.stats.peak=std::max(s.stats.peak,value);}
                                    }
                                    s.stats.nonzero+=audible;
                                }
                            }}
                    }
                }else if(name=="C_GetFrequency")put(arg(1),s.spatial?s.format.rate:wasapi_mix_rate(),64); // 端點時鐘頻率即混音取樣率；空間音訊串流以 48 kHz 物件格式計
                else if(name=="C_GetPosition"){check(arg(1),8);if(arg(2))check(arg(2),8);put(arg(1),s.clock_frames,64);if(arg(2))put(arg(2),runtime_.clock_ticks,64);}
                else if(name=="C_GetCharacteristics")put(arg(1),0);
                else if(name=="CA_SetSampleRate"){
                    // 與 DirectSound SetFrequency 共用同一個播放頻率欄位：輸出取樣率不變，來源依新頻率取用。
                    const auto rate=float_arg(1);if(!std::isfinite(rate) || rate<1000 || rate>384000)result=invalid;else pcm.frequency=static_cast<unsigned>(std::lround(rate));
                }
                else if(name=="V_GetChannelCount")put(arg(1),s.format.channels);
                else if(name=="V_GetChannelVolume"){check(arg(2),4);if(d(1)>=s.format.channels)result=invalid;else put(arg(2),std::bit_cast<std::uint32_t>(s.volumes[d(1)]));}
                else if(name=="V_SetChannelVolume"){
                    std::uint32_t word=d(2);if(!x86_){word=0;for(unsigned b=0;b<4;++b)word|=static_cast<std::uint32_t>(state.xmm[2][b])<<(8*b);}const auto f=std::bit_cast<float>(word);
                    if(d(1)>=s.format.channels || !std::isfinite(f) || f<0 || f>1)result=invalid;else s.volumes[d(1)]=f;
                }else if(name=="V_GetAllVolumes" || name=="V_SetAllVolumes"){
                    if(!arg(2))throw PointerError{};if(d(1)!=s.format.channels)result=invalid;
                    else if(name=="V_GetAllVolumes"){check(arg(2),d(1)*4);for(unsigned i=0;i<d(1);++i)put(arg(2)+i*4,std::bit_cast<std::uint32_t>(s.volumes[i]));}
                    else {auto levels=s.volumes;for(unsigned i=0;i<d(1);++i){levels[i]=std::bit_cast<float>(static_cast<std::uint32_t>(memory.load(GuestAddress{arg(2)+i*4},32)));if(!std::isfinite(levels[i]) || levels[i]<0 || levels[i]>1)result=invalid;}if(!result)s.volumes=levels;}
                }else result=invalid;
                apply_stream_volume(s);
            }else result=invalid;
        }
    }catch(const PointerError&){result=pointer_error;}catch(const MemoryFault&){result=pointer_error;}catch(const std::bad_alloc&){result=0x8007000eU;}
    // 診斷（X64ARM_TRACE_AUDIO=1 或 fail）：印出回傳失敗 HRESULT 的方法，定位音訊中介層初始化失敗的呼叫（成功與 S_FALSE 不印）。
    static const bool trace_failures=[] {const auto* trace=std::getenv("X64ARM_TRACE_AUDIO");
        return trace && (std::string_view(trace)=="1" || std::string_view(trace)=="fail");}();
    if(trace_failures && (result&0x80000000U))std::fprintf(stderr,"[audio_fail] pid=%d %.*s hr=0x%08x\n",static_cast<int>(::getpid()),
        static_cast<int>(name.size()),name.data(),static_cast<unsigned>(result));
    if(!result && !callbacks.empty()){
        try{start_callbacks(state,memory,std::move(callbacks),event_data?Continuation::ReturnZeroFreeHeap:Continuation::Return,event_data);}
        catch(...){if(event_data)(void)free_heap(memory,event_data,state);throw;}
        return std::nullopt;
    }
    if(event_data)(void)free_heap(memory,event_data,state);
    arg.return_to(state,result);return std::nullopt;
}
}
