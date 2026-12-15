// wmvcore.dll：Windows Media Format SDK（wmsdkidl.h／wmsdkvalidate.h）。
// - WMCheckURLExtension／WMCheckURLScheme 依本引擎讀取器實際能開啟的清單判斷：ASF 容器（.asf、.wm、.wma、.wmv、.dvr-ms）與本機
//   file 配置；本引擎不經網路串流 Windows Media（mms／rtsp／http 回 NS_E_INVALID_NAME）。
// - WMIsContentProtected 解析 ASF 標頭：有 Content Encryption／Extended Content Encryption／Advanced Content Encryption 物件或加密串流
//   即為受保護內容。
// - WMCreateSyncReader：IWMSyncReader，同一物件以 QueryInterface 提供 IWMProfile 與 IWMHeaderInfo／2／3（多重 vtable，同一個參考計數）。
//   容器解多工沿用 mf_asf_demux.hpp，視訊／音訊解碼沿用 Media Foundation ASF 讀取器的 AsfStreamOutput（宿主 FFmpeg 解碼、AudioToolbox
//   重取樣），每條影音串流一個輸出（輸出編號＝串流索引）。視訊預設輸出 RGB24（由下而上），可選 NV12、YV12、YUY2、UYVY、YVYU、RGB32、
//   RGB565、RGB555 與 I420／IYUV；音訊預設輸出原取樣率與聲道的 16-bit PCM，可指定任何 PCM（8／16／24／32-bit）或 32-bit 浮點。
//   SetReadStreamSamples 或沒有可用解碼器的串流交付原始壓縮樣本。樣本是客體堆積上的 INSSBuffer。
// 實作政策與限制：
// - OpenStream 在呼叫時把整個 IStream 讀入宿主記憶體（上限 2 GiB），之後不再持有該 IStream。
// - 加密內容不能解密：Open 回 NS_E_PROTECTED_CONTENT。
// - SetRangeByFrame 以 Extended Stream Properties 的平均每幀時間換算時間（固定幀率），不讀取 frame-based 索引。
// - 腳本、圖片、檔案傳輸等非影音串流列在 IWMProfile，但不建立輸出。
// - 讀取器的 IWMProfile／IWMHeaderInfo 描述已開啟的檔案：結構與屬性的修改方法回 E_NOTIMPL（官方文件：只有寫入器與中繼資料編輯器支援）。
// - WMCreateReader：IWMReader，以 QueryInterface 另提供 IWMProfile、IWMHeaderInfo／2／3、IWMReaderAdvanced／2／3／4 與
//   IWMReaderTypeNegotiation。讀取、解碼與輸出格式與同步讀取器共用；Open／OpenStream 之後由每個讀取器一條專屬遞送執行緒
//   （CreateThread，進入點為 internal-wm-async-delivery Run）依序呼叫應用程式的 IWMReaderCallback：OnStatus（WMT_OPENED、
//   WMT_STARTED、WMT_STOPPED、WMT_EOF、WMT_END_OF_SEGMENT、WMT_CLOSED、WMT_ERROR、WMT_END_OF_STREAMING）、OnSample，以及
//   IWMReaderCallbackAdvanced 的 OnStreamSample（SetReceiveStreamSamples）、OnTime（應用程式提供時鐘）、AllocateForOutput／
//   AllocateForStream（應用程式配置樣本緩衝區）。樣本依時間戳與播放速率以 WaitForSingleObjectEx 定時交付（EarlyDataDelivery
//   可提前）；API 只更新狀態、排入通知並以自動重設事件喚醒遞送執行緒。
// - 非同步讀取器只讀本機內容：網路通訊協定（mms、rtsp、http）以 WMT_OPENED 回報 NS_E_INVALID_NAME；播放模式固定為本機
//   （下載／串流模式開啟時回 NS_E_INVALID_REQUEST）、不會緩衝，SaveFileAs（只適用下載模式）回 NS_E_INVALID_REQUEST。
// - 播放速率支援 1.0～10.0；反向播放（-1.0～-10.0）未支援，回 NS_E_INVALID_REQUEST。StartAtPosition 支援 100 奈秒、近似
//   時間與影格編號（以平均每幀時間換算）；播放清單位移與 SMPTE 時間碼回 NS_E_INVALID_REQUEST。
// - WMCreateProfileManager：IWMProfileManager／2＋IWMProfileManagerLanguage，可編輯的 IWMProfile／2／3 與其串流設定、互斥群組、
//   頻寬共享、串流優先順序物件（wm_profile_services.inc）；設定檔 XML 的存讀見 wm_profile.hpp。沒有安裝系統設定檔（微軟內建資料）。
// - WMCreateEditor：IWMMetadataEditor／2，以 QueryInterface 另提供 IWMHeaderInfo／2／3（讀取與讀取器共用，另支援修改）。修改先存在
//   記憶體，Flush 時重組 ASF Header Object 寫回（wm_asf_write.hpp）：新標頭較小時以 Padding Object 補足原大小，否則把標頭之後的
//   內容整段搬移並更新 File Properties 的檔案大小。寫回直接覆寫原檔（中途失敗時檔案可能不完整）。只支援 ASF；MP3（ID3）不支援。
//   讀取器衍生的屬性（Duration、Bitrate、Seekable、FileSize…）唯讀，回 NS_E_ATTRIBUTE_READ_ONLY。
// - WMCreateBackupRestorer：IWMLicenseBackup／IWMLicenseRestore／IWMBackupRestoreProps（wm_backup_services.inc）。沒有 Windows Media DRM
//   授權儲存區，備份與還原的授權為零筆；狀態以遞送執行緒非同步送出。
// - WMCreateWriter：IWMWriter，以 QueryInterface 另提供 IWMWriterAdvanced／2／3 與 IWMHeaderInfo／2／3（wm_writer_services.inc）。ASF
//   多工見 wm_asf_mux.hpp。沒有 Windows Media 編碼器：輸入格式只能是設定檔串流本身的格式（未壓縮或應用程式已壓縮），樣本原樣寫入。
//   SetOutputFilename 建立本引擎的檔案接收端（結束時寫入 Simple Index），AddSink 也接受應用程式的 IWMWriterSink。
#include "x64arm/windows_services.hpp"
#include "x64arm/media_decode.hpp"
#include "x64arm/unicode.hpp"
#include "service_callback_task.hpp"
#include "mf_asf_demux.hpp"
#include "mf_audio_transcoder.hpp"
#include "mf_video_output.hpp"
#include "wm_asf_header.hpp"
#include "wm_profile.hpp"
#include "wm_asf_write.hpp"
#include "wm_asf_mux.hpp"
#include "wm_stream_media.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cfloat>
#include <climits>
#include <cmath>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace x64arm {
namespace {
struct Failure {std::uint32_t code;};
#include "mf_guest_bytestream.hpp"
#include "mf_asf_decode.hpp"
using wm::Id;
using mf::asf_detail::id;
using namespace wm::stream_media; // 格式常數、ASF 串流與 WM_MEDIA_TYPE 互轉（wm_stream_media.hpp，與 MF 的 ASF 設定檔共用）
constexpr std::uint32_t asf_buffer_too_small=0xc00d07d1U,asf_not_found=0xc00d07f0U,asf_invalid_state=0xc00d07f5U;
constexpr std::uint32_t ns_file_not_found=0xc00d001aU,ns_invalid_name=0xc00d001cU,ns_invalid_request=0xc00d002bU,ns_drm_backuprestore_busy=0xc00d2744U,ns_invalid_data=0xc00d002fU,ns_no_stream=0xc00d0033U;
constexpr std::uint32_t ns_invalid_output_format=0xc00d0bbbU,ns_protected_content=0xc00d0bbdU,ns_no_more_samples=0xc00d0bcfU,ns_sdk_buffer_too_small=0xc00d0bd4U;
constexpr std::uint32_t win32_invalid_name=0x8007007bU,win32_name_too_long=0x800700ceU; // HRESULT_FROM_WIN32(ERROR_INVALID_NAME／ERROR_FILENAME_EXCED_RANGE)
constexpr std::uint32_t ns_file_write=0xc00d0018U,ns_file_open_failed=0xc00d001dU,ns_attribute_read_only=0xc00d0bd6U;
constexpr std::uint32_t ns_invalid_stream=0xc00d003cU,ns_invalid_profile=0xc00d0bc6U,ns_nomatching_element=0xc00d1b5eU;
constexpr std::uint32_t e_abort=0x80004004U;
constexpr std::uint32_t ns_invalid_input_format=0xc00d0bb8U,ns_not_configured=0xc00d0bbcU;
constexpr std::uint32_t e_notimpl=0x80004001U,e_nointerface=0x80004002U,e_pointer=0x80004003U,e_unexpected=0x8000ffffU,e_outofmemory=0x8007000eU,e_invalidarg=0x80070057U;
constexpr std::uint32_t fourcc(char a,char b,char c,char d){return static_cast<std::uint8_t>(a)|(static_cast<std::uint32_t>(static_cast<std::uint8_t>(b))<<8)|(static_cast<std::uint32_t>(static_cast<std::uint8_t>(c))<<16)|(static_cast<std::uint32_t>(static_cast<std::uint8_t>(d))<<24);}
constexpr Id iid_unknown=id(0,0,0,{0xc0,0,0,0,0,0,0,0x46});
constexpr Id iid_sync_reader=id(0x9397f121,0x7705,0x4dc9,{0xb0,0x49,0x98,0xb6,0x98,0x18,0x84,0x14});
constexpr Id iid_profile=id(0x96406bdb,0x2b2b,0x11d3,{0xb3,0x6b,0x00,0xc0,0x4f,0x61,0x08,0xff});
constexpr Id iid_stream_config=id(0x96406bdc,0x2b2b,0x11d3,{0xb3,0x6b,0x00,0xc0,0x4f,0x61,0x08,0xff});
constexpr Id iid_stream_list=id(0x96406bdd,0x2b2b,0x11d3,{0xb3,0x6b,0x00,0xc0,0x4f,0x61,0x08,0xff});
constexpr Id iid_mutual_exclusion=id(0x96406bde,0x2b2b,0x11d3,{0xb3,0x6b,0x00,0xc0,0x4f,0x61,0x08,0xff});
constexpr Id iid_media_props=id(0x96406bce,0x2b2b,0x11d3,{0xb3,0x6b,0x00,0xc0,0x4f,0x61,0x08,0xff});
constexpr Id iid_output_media_props=id(0x96406bd7,0x2b2b,0x11d3,{0xb3,0x6b,0x00,0xc0,0x4f,0x61,0x08,0xff});
constexpr Id iid_header_info=id(0x96406bda,0x2b2b,0x11d3,{0xb3,0x6b,0x00,0xc0,0x4f,0x61,0x08,0xff});
constexpr Id iid_header_info2=id(0x15cf9781,0x454e,0x482e,{0xb3,0x93,0x85,0xfa,0xe4,0x87,0xa8,0x10});
constexpr Id iid_header_info3=id(0x15cc68e3,0x27cc,0x4ecd,{0xb2,0x22,0x3f,0x5d,0x02,0xd8,0x0b,0xd5});
constexpr Id iid_buffer=id(0xe1cd3524,0x03d7,0x11d2,{0x9e,0xed,0x00,0x60,0x97,0xd2,0xd7,0xcf});
constexpr Id iid_reader=id(0x96406bd6,0x2b2b,0x11d3,{0xb3,0x6b,0x00,0xc0,0x4f,0x61,0x08,0xff});
constexpr Id iid_reader_advanced=id(0x96406bea,0x2b2b,0x11d3,{0xb3,0x6b,0x00,0xc0,0x4f,0x61,0x08,0xff});
constexpr Id iid_reader_advanced2=id(0xae14a945,0xb90c,0x4d0d,{0x91,0x27,0x80,0xd6,0x65,0xf7,0xd7,0x3e});
constexpr Id iid_reader_advanced3=id(0x5dc0674b,0xf04b,0x4a4e,{0x9f,0x2a,0xb1,0xaf,0xde,0x2c,0x81,0x00});
constexpr Id iid_reader_advanced4=id(0x945a76a2,0x12ae,0x4d48,{0xbd,0x3c,0xcd,0x1d,0x90,0x39,0x9b,0x85});
constexpr Id iid_type_negotiation=id(0xfdbe5592,0x81a1,0x41ea,{0x93,0xbd,0x73,0x5c,0xad,0x1a,0xdc,0x05});
constexpr Id iid_reader_callback_advanced=id(0x96406beb,0x2b2b,0x11d3,{0xb3,0x6b,0x00,0xc0,0x4f,0x61,0x08,0xff});
constexpr Id iid_license_backup=id(0x05e5ac9f,0x3fb6,0x4508,{0xbb,0x43,0xa4,0x06,0x7b,0xa1,0xeb,0xe8});
constexpr Id iid_license_restore=id(0xc70b6334,0xa22e,0x4efb,{0xa2,0x45,0x15,0xe6,0x5a,0x00,0x4a,0x13});
constexpr Id iid_backup_restore_props=id(0x3c8e0da6,0x996f,0x4ff3,{0xa1,0xaf,0x48,0x38,0xf9,0x37,0x7e,0x2e});
constexpr Id iid_metadata_editor=id(0x96406bd9,0x2b2b,0x11d3,{0xb3,0x6b,0x00,0xc0,0x4f,0x61,0x08,0xff});
constexpr Id iid_metadata_editor2=id(0x203cffe3,0x2e18,0x4fdf,{0xb5,0x9d,0x6e,0x71,0x53,0x05,0x34,0xcf});
constexpr Id iid_writer=id(0x96406bd4,0x2b2b,0x11d3,{0xb3,0x6b,0x00,0xc0,0x4f,0x61,0x08,0xff});
constexpr Id iid_writer_advanced=id(0x96406be3,0x2b2b,0x11d3,{0xb3,0x6b,0x00,0xc0,0x4f,0x61,0x08,0xff});
constexpr Id iid_writer_advanced2=id(0x962dc1ec,0xc046,0x4db8,{0x9c,0xc7,0x26,0xce,0xae,0x50,0x08,0x17});
constexpr Id iid_writer_advanced3=id(0x2cd6492d,0x7c37,0x4e76,{0x9d,0x3b,0x59,0x26,0x11,0x83,0xa2,0x2e});
constexpr Id iid_writer_sink=id(0x96406be4,0x2b2b,0x11d3,{0xb3,0x6b,0x00,0xc0,0x4f,0x61,0x08,0xff});
constexpr Id iid_writer_file_sink=id(0x96406be5,0x2b2b,0x11d3,{0xb3,0x6b,0x00,0xc0,0x4f,0x61,0x08,0xff});
constexpr Id iid_input_media_props=id(0x96406bd5,0x2b2b,0x11d3,{0xb3,0x6b,0x00,0xc0,0x4f,0x61,0x08,0xff});
constexpr Id iid_profile2=id(0x07e72d33,0xd94e,0x4be7,{0x88,0x43,0x60,0xae,0x5f,0xf7,0xe5,0xf5});
constexpr Id iid_profile3=id(0x00ef96cc,0xa461,0x4546,{0x8b,0xcd,0xc9,0xa2,0x8f,0x0e,0x06,0xf5});
constexpr Id iid_profile_manager=id(0xd16679f2,0x6ca0,0x472d,{0x8d,0x31,0x2f,0x5d,0x55,0xae,0xe1,0x55});
constexpr Id iid_profile_manager2=id(0x7a924e51,0x73c1,0x494d,{0x80,0x19,0x23,0xd3,0x7e,0xd9,0xb8,0x9a});
constexpr Id iid_profile_manager_language=id(0xba4dcc78,0x7ee0,0x4ab8,{0xb2,0x7a,0xdb,0xce,0x8b,0xc5,0x14,0x54});
constexpr Id iid_stream_config2=id(0x7688d8cb,0xfc0d,0x43bd,{0x94,0x59,0x5a,0x8d,0xec,0x20,0x0c,0xfa});
constexpr Id iid_stream_config3=id(0xcb164104,0x3aa9,0x45a7,{0x9a,0xc9,0x4d,0xae,0xe1,0x31,0xd6,0xe1});
constexpr Id iid_video_media_props=id(0x96406bcf,0x2b2b,0x11d3,{0xb3,0x6b,0x00,0xc0,0x4f,0x61,0x08,0xff});
constexpr Id iid_mutual_exclusion2=id(0x0302b57d,0x89d1,0x4ba2,{0x85,0xc9,0x16,0x6f,0x2c,0x53,0xeb,0x91});
constexpr Id iid_bandwidth_sharing=id(0xad694af1,0xf8d9,0x42f8,{0xbc,0x47,0x70,0x31,0x1b,0x0c,0x4f,0x9e});
constexpr Id iid_stream_prioritization=id(0x8c1c6090,0xf9a8,0x4748,{0x8e,0xc3,0xdd,0x11,0x08,0xba,0x1e,0x77});
constexpr Id mutex_bitrate=id(0xd6e22a01,0x35da,0x11d1,{0x90,0x34,0x00,0xa0,0xc9,0x03,0x49,0xbe});       // CLSID_WMMUTEX_Bitrate
constexpr Id sharing_exclusive=id(0xaf6060aa,0x5197,0x11d2,{0xb6,0xaf,0x00,0xc0,0x4f,0xd9,0x08,0xe9});   // CLSID_WMBandwidthSharing_Exclusive
constexpr Id sharing_partial=id(0xaf6060ab,0x5197,0x11d2,{0xb6,0xaf,0x00,0xc0,0x4f,0xd9,0x08,0xe9});     // CLSID_WMBandwidthSharing_Partial

// WM_MEDIA_TYPE 的宿主表示；format 是 pbFormat 指向的 cbFormat bytes。
using wm::MediaType;

// 未壓縮視訊輸出。前 9 種依序列舉（GetOutputFormat），I420／IYUV 只接受 SetOutputProps 指定。
enum class VideoKind {Nv12,Yv12,Yuy2,Uyvy,Yvyu,Rgb32,Rgb24,Rgb565,Rgb555,I420,Iyuv};
constexpr std::size_t enumerated_video_kinds=9;
bool rgb(VideoKind k){return k==VideoKind::Rgb32 || k==VideoKind::Rgb24 || k==VideoKind::Rgb565 || k==VideoKind::Rgb555;}
Id kind_subtype(VideoKind k){
    switch(k){
    case VideoKind::Nv12:return fourcc_guid(fourcc('N','V','1','2'));case VideoKind::Yv12:return fourcc_guid(fourcc('Y','V','1','2'));
    case VideoKind::Yuy2:return fourcc_guid(fourcc('Y','U','Y','2'));case VideoKind::Uyvy:return fourcc_guid(fourcc('U','Y','V','Y'));
    case VideoKind::Yvyu:return fourcc_guid(fourcc('Y','V','Y','U'));case VideoKind::I420:return fourcc_guid(fourcc('I','4','2','0'));
    case VideoKind::Iyuv:return fourcc_guid(fourcc('I','Y','U','V'));case VideoKind::Rgb32:return subtype_rgb32;case VideoKind::Rgb24:return subtype_rgb24;
    case VideoKind::Rgb565:return subtype_rgb565;case VideoKind::Rgb555:return subtype_rgb555;
    }
    return {};
}
unsigned kind_bits(VideoKind k){
    switch(k){case VideoKind::Rgb32:return 32;case VideoKind::Rgb24:return 24;case VideoKind::Yuy2:case VideoKind::Uyvy:case VideoKind::Yvyu:case VideoKind::Rgb565:case VideoKind::Rgb555:return 16;default:return 12;}
}
std::uint32_t kind_compression(VideoKind k){
    if(k==VideoKind::Rgb565)return 3; // BI_BITFIELDS
    if(rgb(k))return 0;               // BI_RGB
    return get32(kind_subtype(k),0);  // FOURCC
}
// 解碼端實際產生的配置：RGB24／RGB565／RGB555 先轉成由上而下的 BGRA、YVYU 先轉成 YUY2，交付前再換成要求的格式。
mf::VideoFormat kind_base(VideoKind k){
    switch(k){
    case VideoKind::Nv12:return mf::VideoFormat::Nv12;case VideoKind::Yv12:return mf::VideoFormat::Yv12;case VideoKind::I420:case VideoKind::Iyuv:return mf::VideoFormat::I420;
    case VideoKind::Yuy2:case VideoKind::Yvyu:return mf::VideoFormat::Yuy2;case VideoKind::Uyvy:return mf::VideoFormat::Uyvy;default:return mf::VideoFormat::Bgra;
    }
}
std::uint32_t dib_stride(std::uint32_t width,unsigned bits){return static_cast<std::uint32_t>(((std::uint64_t{width}*bits+31)/32)*4);}
mf::VideoLayout base_layout(VideoKind k,std::uint32_t w,std::uint32_t h,bool bottom_up){
    if(k==VideoKind::Rgb32)return mf::video_layout(mf::VideoFormat::Bgra,w,h,true,bottom_up?-static_cast<std::int64_t>(w)*4:static_cast<std::int64_t>(w)*4);
    return mf::video_layout(kind_base(k),w,h,true,0);
}
std::size_t kind_size(VideoKind k,std::uint32_t w,std::uint32_t h,bool bottom_up){
    if(k==VideoKind::Rgb24 || k==VideoKind::Rgb565 || k==VideoKind::Rgb555)return static_cast<std::size_t>(dib_stride(w,kind_bits(k)))*h;
    return base_layout(k,w,h,bottom_up).size;
}
// 解碼端配置 → 要求的格式。
std::vector<std::uint8_t> finish_frame(VideoKind k,std::vector<std::uint8_t> bytes,std::uint32_t w,std::uint32_t h,bool bottom_up){
    if(k==VideoKind::Yvyu){for(std::size_t n=0;n+3<bytes.size();n+=4)std::swap(bytes[n+1],bytes[n+3]);return bytes;}
    if(k!=VideoKind::Rgb24 && k!=VideoKind::Rgb565 && k!=VideoKind::Rgb555)return bytes;
    const auto stride=dib_stride(w,kind_bits(k));std::vector<std::uint8_t> out(static_cast<std::size_t>(stride)*h);
    if(bytes.size()<static_cast<std::size_t>(w)*4*h)throw std::runtime_error("BGRA 畫面資料不完整");
    for(std::uint32_t y=0;y<h;++y){
        const auto* src=bytes.data()+static_cast<std::size_t>(y)*w*4;auto* dst=out.data()+static_cast<std::size_t>(bottom_up?h-1-y:y)*stride;
        for(std::uint32_t x=0;x<w;++x){
            const std::uint32_t b=src[x*4],g=src[x*4+1],r=src[x*4+2];
            if(k==VideoKind::Rgb24){dst[x*3]=static_cast<std::uint8_t>(b);dst[x*3+1]=static_cast<std::uint8_t>(g);dst[x*3+2]=static_cast<std::uint8_t>(r);}
            else{
                const auto v=k==VideoKind::Rgb565?static_cast<std::uint16_t>(((r>>3)<<11)|((g>>2)<<5)|(b>>3)):static_cast<std::uint16_t>(((r>>3)<<10)|((g>>3)<<5)|(b>>3));
                dst[x*2]=static_cast<std::uint8_t>(v);dst[x*2+1]=static_cast<std::uint8_t>(v>>8);
            }
        }
    }
    return out;
}
// 輸出格式：compressed 時交付原始樣本，否則依串流類型使用 video 或 audio。
struct OutputFormat {bool compressed{};VideoKind video{VideoKind::Rgb24};bool bottom_up{true};mf::AudioOutput audio{};};
MediaType video_type(const mf::AsfStream& stream,VideoKind k,bool bottom_up){
    const auto size=kind_size(k,stream.width,stream.height,bottom_up);
    const auto height=rgb(k) && !bottom_up?-static_cast<std::int32_t>(stream.height):static_cast<std::int32_t>(stream.height);
    auto bitmap=bitmap_header(stream.width,height,kind_bits(k),kind_compression(k),static_cast<std::uint32_t>(size));
    if(k==VideoKind::Rgb565){put32(bitmap,0xf800);put32(bitmap,0x07e0);put32(bitmap,0x001f);}
    const auto bitrate=stream.frame_time?static_cast<std::uint32_t>(std::min<std::uint64_t>(UINT32_MAX,static_cast<std::uint64_t>(size)*8U*10000000U/stream.frame_time)):0U;
    return {media_video,kind_subtype(k),true,false,static_cast<std::uint32_t>(size),format_video_info,video_info(stream.width,stream.height,bitrate,stream.frame_time,bitmap)};
}
std::uint32_t speaker_mask(unsigned channels){
    constexpr std::array<std::uint32_t,8> masks{0x4,0x3,0x7,0x33,0x37,0x3f,0x13f,0x63f};return channels>=1 && channels<=8?masks[channels-1]:0;
}
MediaType audio_type(const mf::AudioOutput& out){
    std::vector<std::uint8_t> wave;const auto align=out.frame_bytes();const bool extensible=out.channels>2 || out.bits>16;
    put16(wave,extensible?0xfffeU:out.floating?3U:1U);put16(wave,out.channels);put32(wave,out.rate);put32(wave,out.rate*align);put16(wave,align);put16(wave,out.bits);
    if(extensible){put16(wave,22);put16(wave,out.bits);put32(wave,speaker_mask(out.channels));const auto sub=out.floating?subtype_float:subtype_pcm;wave.insert(wave.end(),sub.begin(),sub.end());}
    else put16(wave,0);
    return {media_audio,out.floating?subtype_float:subtype_pcm,true,false,align,format_wave,std::move(wave)};
}
// Stream Properties 的原始格式 → 壓縮媒體型別。二進位串流的型別記錄在自己的 Type-Specific Data。
// 視訊樣本是否未壓縮（每一幀都是關鍵畫面）：BI_RGB／BI_BITFIELDS 或本引擎可輸出的 YUV 格式（含 I420／IYUV）。
bool raw_video(const wm::MuxStream& s){
    if(!s.video || s.specific.size()<11+40)return false;
    const auto compression=get32(s.specific,11+16);if(compression==0 || compression==3)return true;
    for(std::size_t k=0;k<=static_cast<std::size_t>(VideoKind::Iyuv);++k)if(get32(kind_subtype(static_cast<VideoKind>(k)),0)==compression)return true;
    return false;
}
// SetProfile 的格式檢查（官方文件列為 NS_E_INVALID_STREAM 的情況）：音訊的聲道數與取樣率不可為 0；PCM／IEEE 浮點（含
// WAVE_FORMAT_EXTENSIBLE 的對應 SubFormat）須 nBlockAlign＝聲道數×位元數÷8、nAvgBytesPerSec＝取樣率×nBlockAlign；視訊寬、高不可為 0，
// 未壓縮（BI_RGB／BI_BITFIELDS）的位元數不可為 0，biSizeImage 為 0 或等於每列 4 位元組對齊的影像大小。
bool valid_stream_format(const wm::MuxStream& s){
    std::span<const std::uint8_t> f(s.specific);
    if(s.type==mf::asf_detail::audio_media){
        const auto tag=get16(f,0),channels=get16(f,2),align=get16(f,12),depth=get16(f,14);const auto rate=get32(f,4),average=get32(f,8);
        if(!channels || !rate)return false;
        bool linear=tag==1 || tag==3;
        if(tag==0xfffeU && f.size()>=40 && get16(f,16)>=22){
            const auto pcm=fourcc_guid(1),ieee=fourcc_guid(3);
            linear=std::equal(pcm.begin(),pcm.end(),f.begin()+24) || std::equal(ieee.begin(),ieee.end(),f.begin()+24);
        }
        if(linear && (!depth || align!=std::uint32_t{channels}*depth/8 || average!=std::uint64_t{rate}*align))return false;
        return true;
    }
    if(s.video){
        if(f.size()<11+40 || !get32(f,0) || !get32(f,4))return false;
        const auto bitmap=f.subspan(11);const auto compression=get32(bitmap,16);
        if(compression!=0 && compression!=3)return true;
        const auto depth=get16(bitmap,14);if(!depth)return false;
        const auto magnitude=[](std::uint32_t value){const auto v=static_cast<std::int32_t>(value);return static_cast<std::uint64_t>(v<0?-static_cast<std::int64_t>(v):v);};
        const auto stride=(magnitude(get32(bitmap,4))*depth+31)/32*4;const auto image=get32(bitmap,20);
        return !image || image==stride*magnitude(get32(bitmap,8));
    }
    return true;
}
// SetInputProps：本引擎沒有編碼器，輸入格式必須與串流格式相同（主類型、子類型、格式類型；音訊比對 WAVEFORMATEX 的前 16 位元組，
// 視訊比對 BITMAPINFOHEADER 的寬、高（不分方向）、位元數與壓縮格式）。
bool same_input(const MediaType& a,const MediaType& b){
    if(a.major!=b.major || a.subtype!=b.subtype || a.format_type!=b.format_type)return false;
    if(a.major==media_audio)return a.format.size()>=16 && b.format.size()>=16 && std::equal(a.format.begin(),a.format.begin()+16,b.format.begin());
    if(a.major==media_video){
        const std::size_t at=a.format_type==format_video_info2?72:48;if(a.format.size()<at+40 || b.format.size()<at+40)return false;
        const auto height=[&](const MediaType& t){const auto v=static_cast<std::int32_t>(get32(t.format,at+8));return v<0?-static_cast<std::int64_t>(v):static_cast<std::int64_t>(v);};
        return get32(a.format,at+4)==get32(b.format,at+4) && height(a)==height(b) && get16(a.format,at+14)==get16(b.format,at+14) && get32(a.format,at+16)==get32(b.format,at+16);
    }
    return true;
}
// SetOutputProps 指定的媒體型別 → 輸出格式；不支援時回空值（NS_E_INVALID_OUTPUT_FORMAT）。不做縮放：尺寸必須與串流相同。
std::optional<OutputFormat> parse_output(const MediaType& type,const mf::AsfStream& stream){
    std::span<const std::uint8_t> format(type.format);OutputFormat out;
    if(stream.video){
        if(type.major!=media_video)return std::nullopt;
        std::size_t at=0;if(type.format_type==format_video_info)at=48;else if(type.format_type==format_video_info2)at=72;else return std::nullopt;
        if(format.size()<at+40)return std::nullopt;
        constexpr std::array<VideoKind,11> kinds{VideoKind::Nv12,VideoKind::Yv12,VideoKind::Yuy2,VideoKind::Uyvy,VideoKind::Yvyu,VideoKind::Rgb32,VideoKind::Rgb24,VideoKind::Rgb565,VideoKind::Rgb555,VideoKind::I420,VideoKind::Iyuv};
        const auto found=std::find_if(kinds.begin(),kinds.end(),[&](VideoKind k){return kind_subtype(k)==type.subtype;});if(found==kinds.end())return std::nullopt;
        const auto height=static_cast<std::int32_t>(get32(format,at+8));const auto magnitude=height<0?-static_cast<std::int64_t>(height):height;
        if(get32(format,at+4)!=stream.width || magnitude!=stream.height)return std::nullopt;
        out.video=*found;out.bottom_up=rgb(*found) && height>0;return out;
    }
    if(type.major!=media_audio || type.format_type!=format_wave || format.size()<16)return std::nullopt;
    auto tag=get16(format,0);const auto channels=get16(format,2);const auto rate=get32(format,4);const auto align=get16(format,12);const auto bits=get16(format,14);
    if(tag==0xfffe){
        if(format.size()<40)return std::nullopt;Id sub{};std::copy_n(format.begin()+24,16,sub.begin());
        if(sub==subtype_pcm)tag=1;else if(sub==subtype_float)tag=3;else return std::nullopt;
    }
    const bool floating=tag==3;
    if((tag!=1 && tag!=3) || (type.subtype!=subtype_pcm && type.subtype!=subtype_float) || (type.subtype==subtype_float)!=floating)return std::nullopt;
    if(!channels || channels>8 || !rate || rate>384000U || (floating?bits!=32:bits!=8 && bits!=16 && bits!=24 && bits!=32) || static_cast<unsigned>(align)!=channels*(bits/8U))return std::nullopt;
    out.audio={rate,channels,bits,floating};return out;
}
// Get/SetOutputSetting 支援的設定（wmsdkidl.h 的 g_wsz* 名稱）。sync＝同步讀取器支援；writable＝可設定。
struct SettingInfo {std::u16string_view name;wm::AttrType type;bool sync,writable;};
constexpr SettingInfo output_settings[]{
    {u"AllowInterlacedOutput",wm::AttrType::Bool,true,true},{u"DedicatedDeliveryThread",wm::AttrType::Bool,false,true},{u"DeliverOnReceive",wm::AttrType::Bool,true,true},
    {u"DynamicRangeControl",wm::AttrType::Dword,true,true},{u"EarlyDataDelivery",wm::AttrType::Dword,true,true},{u"EnableDiscreteOutput",wm::AttrType::Bool,true,true},
    {u"EnableFrameInterpolation",wm::AttrType::Bool,true,true},{u"JustInTimeDecode",wm::AttrType::Bool,false,true},{u"NeedsPreviousSample",wm::AttrType::Bool,true,false},
    {u"ScrambledAudio",wm::AttrType::Bool,true,true},{u"SingleOutputBuffer",wm::AttrType::Bool,false,true},{u"SoftwareScaling",wm::AttrType::Bool,true,true},
    {u"SpeakerConfig",wm::AttrType::Dword,true,true},{u"StreamLanguage",wm::AttrType::Word,true,true},{u"VideoSampleDurations",wm::AttrType::Bool,true,true},
    {u"EnableWMAProSPDIFOutput",wm::AttrType::Bool,true,true},
};
std::size_t attr_size(wm::AttrType type){return type==wm::AttrType::Word?2:4;}

struct WmOutput {
    std::size_t stream{};                  // AsfMovie::streams 的索引
    bool decodable{},compressed{},discontinuity{};std::uint32_t selection{2}; // WMT_STREAM_SELECTION：0 OFF、1 CLEANPOINT_ONLY、2 ON
    bool need_key{};                       // 解碼器重建或串流重新開啟後，視訊要等到 keyframe 才開始交付
    OutputFormat format;std::unique_ptr<AsfStreamOutput> decode;
    std::map<std::u16string,std::vector<std::uint8_t>,std::less<>> settings;
};
struct WmReader {
    std::uint32_t references{1};
    std::shared_ptr<HostFile> file;std::vector<std::uint8_t> bytes;std::uint64_t size{};
    std::shared_ptr<const mf::AsfMovie> movie;wm::Header header;std::vector<wm::Attribute> attributes;
    mf::AsfDemux demux;std::vector<WmOutput> outputs;
    std::int64_t range_start{},range_end{INT64_MAX};bool range_hit{}; // range_hit：有串流因範圍結尾被結束並從解多工器關閉
    std::u16string name,description;bool opening{};
    // 中繼資料編輯器（WMCreateEditor）：editor 為物件種類；editing 時只解析了標頭（沒有 movie 與輸出），attributes 前 derived 筆是唯讀的
    // 衍生屬性；header_bytes 是原本的 Header Object，changes 記錄 Flush 要重建的類別。
    bool editor{},editing{},writable{};std::size_t derived{};std::vector<std::uint8_t> header_bytes;wm::HeaderChanges changes;
    // 寫入器（WMCreateWriter）的 IWMHeaderInfo 也用這個狀態（editor、editing 為真）：writer 時衍生屬性的名稱唯讀，locked 在 BeginWriting
    // 到 EndWriting 之間禁止修改。
    bool writer{},locked{};
    bool open()const{return static_cast<bool>(movie) || editing;}
    void read(std::uint64_t at,std::span<std::uint8_t> out){
        if(at>size || out.size()>size-at)throw std::invalid_argument("ASF 讀取超出檔案");
        if(!file){std::copy_n(bytes.begin()+static_cast<std::ptrdiff_t>(at),out.size(),out.begin());return;}
        while(!out.empty()){
            const auto r=file->read(out,at);if(r.error)throw Failure{0x80070000U|(r.error&0xffffU)};if(!r.bytes || r.bytes>out.size())throw std::invalid_argument("ASF 檔案截斷");
            at+=r.bytes;out=out.subspan(static_cast<std::size_t>(r.bytes));
        }
    }
    void close(){file.reset();bytes.clear();bytes.shrink_to_fit();size=0;movie.reset();header={};attributes.clear();demux=mf::AsfDemux{};outputs.clear();range_start=0;range_end=INT64_MAX;range_hit=false;
        editing=writable=false;derived=0;header_bytes.clear();header_bytes.shrink_to_fit();changes={};}
    std::optional<std::size_t> output_for(std::uint32_t number)const{
        if(!movie)return std::nullopt;for(std::size_t n=0;n<outputs.size();++n)if(movie->streams[outputs[n].stream].number==number)return n;return std::nullopt;
    }
    const mf::AsfStream& stream_of(const WmOutput& o)const{return movie->streams[o.stream];}
};
// 輸出的預設格式：視訊 RGB24（由下而上）、音訊原取樣率與聲道的 16-bit PCM；沒有解碼器時交付原始樣本。
OutputFormat default_format(const mf::AsfStream& stream,bool decodable){
    OutputFormat out;if(!decodable){out.compressed=true;return out;}
    if(stream.audio)out.audio={stream.sample_rate,stream.channels,16,false};
    return out;
}
// 第 index 個可列舉格式；超出範圍回空值。
std::optional<OutputFormat> enumerated_format(const mf::AsfStream& stream,bool decodable,std::uint32_t index){
    if(!decodable){if(index)return std::nullopt;OutputFormat out;out.compressed=true;return out;}
    OutputFormat out;
    if(stream.video){if(index>=enumerated_video_kinds)return std::nullopt;out.video=static_cast<VideoKind>(index);out.bottom_up=rgb(out.video);return out;}
    const unsigned other=stream.channels==2?1U:2U;
    if(index==0)out.audio={stream.sample_rate,stream.channels,16,false};else if(index==1)out.audio={stream.sample_rate,stream.channels,8,false};
    else if(index==2)out.audio={stream.sample_rate,other,16,false};else return std::nullopt;
    return out;
}
MediaType format_type(const WmReader& r,const WmOutput& o,const OutputFormat& f){
    const auto& stream=r.stream_of(o);
    if(f.compressed){const auto* raw=r.header.find(stream.number);return raw?compressed_type(*raw):MediaType{};}
    return stream.video?video_type(stream,f.video,f.bottom_up):audio_type(f.audio);
}
std::uint32_t max_output_size(const WmReader& r,const WmOutput& o){
    const auto& stream=r.stream_of(o);
    if(o.format.compressed || o.compressed){const auto* raw=r.header.find(stream.number);return raw && raw->max_object?raw->max_object:stream.video?stream.width*stream.height*4U:65536U;}
    if(stream.video)return static_cast<std::uint32_t>(kind_size(o.format.video,stream.width,stream.height,o.format.bottom_up));
    return std::max<std::uint32_t>(16384U,o.format.audio.rate/4U)*o.format.audio.frame_bytes();
}
// 依目前的格式建立輸出的解碼狀態；解碼器建立失敗以 runtime_error 回報。
void ensure_decode(const WmReader& r,WmOutput& o){
    if(o.decode)return;const auto& stream=r.stream_of(o);
    auto out=std::make_unique<AsfStreamOutput>();out->frame_time=stream.frame_time;
    if(!o.compressed && !o.format.compressed){
        if(stream.video){
            out->layout=base_layout(o.format.video,stream.width,stream.height,o.format.bottom_up);
            out->video=std::make_unique<media::VideoDecoder>(media::CompressedVideo{stream.fourcc,stream.width,stream.height,stream.extra});
        }else{
            out->audio=std::make_unique<media::AudioDecoder>(media::CompressedAudio{stream.format_tag,stream.channels,stream.block_align,stream.bits,stream.sample_rate,stream.bytes_per_second,stream.extra});
            const auto rate=out->audio->rate(),channels=out->audio->channels();out->output=o.format.audio;
            if(!(o.format.audio.floating && o.format.audio.bits==32 && o.format.audio.rate==rate && o.format.audio.channels==channels))
                out->transcoder=std::make_unique<mf::AudioTranscoder>(mf::AudioInput{false,{},rate,channels,32,channels*4U,true},o.format.audio);
        }
    }
    out->discontinuity=std::exchange(o.discontinuity,false);o.decode=std::move(out);
}
void apply_selection(WmReader& r){for(const auto& o:r.outputs)r.demux.select(r.stream_of(o).number,o.selection!=0);}
// 播放中更換輸出格式（SetOutputProps／SetReadStreamSamples）：新設定從下一個 GetNextSample 起生效，解碼器與參考畫面保留。
// 視訊只換解碼端配置：已排入的畫面若底層配置相同，交付時依新格式完成；不同則丟棄並標記不連續。
// 音訊只換轉換器：舊轉換器的延遲資料與已排入的資料一起由舊格式重新轉成新格式。
// 壓縮／未壓縮交付互換時解碼器須建立或移除：已排入的資料丟棄，視訊從下一個 keyframe 起交付。
void retarget(const WmReader& r,WmOutput& o,const OutputFormat& next,bool compressed){
    const bool was_raw=o.compressed || o.format.compressed,raw=compressed || next.compressed;
    const auto previous=o.format;o.format=next;o.compressed=compressed;
    if(!o.decode || (was_raw && raw))return; // 尚未建立（下一次 pump 依新格式建立），或兩者都交付原始樣本
    const auto& stream=r.stream_of(o);
    if(was_raw!=raw){o.decode.reset();o.discontinuity=true;o.need_key=stream.video;return;}
    try{
        auto& d=*o.decode;
        if(d.video){
            const auto before=base_layout(previous.video,stream.width,stream.height,previous.bottom_up),after=base_layout(next.video,stream.width,stream.height,next.bottom_up);
            if(before.format!=after.format || before.stride!=after.stride || before.size!=after.size || before.bottom_up!=after.bottom_up){
                if(!d.ready.empty()){d.ready.clear();d.discontinuity=true;}
            }
            d.layout=after;return;
        }
        if(!d.audio)return;
        const auto rate=d.audio->rate(),channels=d.audio->channels();
        std::unique_ptr<mf::AudioTranscoder> transcoder;
        if(!(next.audio.floating && next.audio.bits==32 && next.audio.rate==rate && next.audio.channels==channels))
            transcoder=std::make_unique<mf::AudioTranscoder>(mf::AudioInput{false,{},rate,channels,32,channels*4U,true},next.audio);
        if(d.transcoder){
            auto tail=d.transcoder->drain();
            if(!tail.empty()){const auto frames=tail.size()/previous.audio.frame_bytes();d.push(std::move(tail),d.audio_next==INT64_MIN?0:d.audio_next,static_cast<std::uint64_t>(static_cast<__int128>(frames)*10000000/previous.audio.rate),true);}
        }
        if(!(previous.audio==next.audio) && !d.ready.empty()){
            mf::AudioTranscoder convert(mf::AudioInput{false,{},previous.audio.rate,previous.audio.channels,previous.audio.bits,previous.audio.frame_bytes(),previous.audio.floating},next.audio);
            std::deque<AsfDecodedSample> converted;bool carry=false;std::int64_t end=0;
            const auto emit=[&](std::vector<std::uint8_t> bytes,std::int64_t time,bool gap){
                if(bytes.empty()){carry=carry || gap;return;}
                const auto frames=bytes.size()/next.audio.frame_bytes();
                converted.push_back({std::move(bytes),time,static_cast<std::uint64_t>(static_cast<__int128>(frames)*10000000/next.audio.rate),true,carry || gap});carry=false;
            };
            for(auto& sample:d.ready){end=sample.time+static_cast<std::int64_t>(sample.duration.value_or(0));emit(convert.push(sample.bytes),sample.time,sample.discontinuity);}
            emit(convert.drain(),end,false);
            d.ready=std::move(converted);
        }
        d.output=next.audio;d.transcoder=std::move(transcoder);
    }catch(const std::exception&){o.decode.reset();o.discontinuity=true;o.need_key=stream.video;} // 無法沿用：下一次 pump 依新格式重建
}
// 讀取並解碼，直到指定輸出（或任一已選取輸出）有樣本，或全部結束。範圍結尾之後的物件結束該輸出。
void pump(WmReader& r,std::optional<std::size_t> index){
    for(auto& o:r.outputs)if(o.selection)ensure_decode(r,o);
    const auto satisfied=[&]{
        if(index){const auto& d=*r.outputs[*index].decode;return !d.ready.empty() || d.ended;}
        bool ended=true;for(const auto& o:r.outputs)if(o.selection){if(!o.decode->ready.empty())return true;ended=ended && o.decode->ended;}
        return ended;
    };
    const auto read=[&r](std::uint64_t at,std::span<std::uint8_t> bytes){r.read(at,bytes);return mf::AsfReadReady{};};
    while(!satisfied()){
        const auto number=index?r.stream_of(r.outputs[*index]).number:std::uint8_t{0};
        auto media=mf::asf_run(mf::asf_next_object_async(*r.movie,r.demux,number,read));
        if(!media){
            if(index)r.outputs[*index].decode->finish();else for(auto& o:r.outputs)if(o.selection)o.decode->finish();
            break;
        }
        const auto found=r.output_for(media->stream);if(!found || !r.outputs[*found].selection)continue;
        auto& o=r.outputs[*found];const auto& stream=r.stream_of(o);
        if(media->time>=r.range_end){o.decode->finish();r.demux.select(media->stream,false);r.range_hit=true;continue;}
        // 範圍開頭之前、整段都在開頭之前的音訊不交付；視訊從開頭之前的 keyframe 開始交付。
        if(stream.audio && media->time<r.range_start && stream.bytes_per_second &&
           media->time+static_cast<std::int64_t>(media->bytes.size()*10000000ULL/stream.bytes_per_second)<=r.range_start)continue;
        if(o.selection==1 && !media->key)continue;
        if(o.need_key){if(!media->key)continue;o.need_key=false;}
        o.decode->consume(*media);
    }
}
// 標頭中互斥群組的預設選取：位元率互斥保留位元率最高的串流，其他類型保留第一個；其餘串流關閉。
void default_selection(WmReader& r){
    for(const auto& group:r.header.exclusions){
        std::optional<std::size_t> keep;
        for(const auto number:group.streams){
            const auto o=r.output_for(number);if(!o)continue;
            if(!keep){keep=o;continue;}
            if(group.type==mutex_bitrate){const auto* a=r.header.find(number);const auto* b=r.header.find(r.stream_of(r.outputs[*keep]).number);if(a && b && a->bitrate>b->bitrate)keep=o;}
        }
        for(const auto number:group.streams)if(const auto o=r.output_for(number);o && o!=keep)r.outputs[*o].selection=0;
    }
}
// 中繼資料編輯器：r.file 與 r.size 已設定，只解析標頭（不建立輸出），保留原本的 Header Object 供 Flush 重組。
std::uint32_t open_editor(WmReader& r){
    try{
        std::array<std::uint8_t,30> head{};if(r.size<30)return ns_invalid_data;r.read(0,head);
        if(!mf::asf_signature(head))return ns_invalid_data;
        const auto header_size=mf::asf_detail::le(head,16,8);if(header_size<30 || header_size>r.size || header_size>64U*1024U*1024U)return ns_invalid_data;
        r.header_bytes.resize(static_cast<std::size_t>(header_size));r.read(0,r.header_bytes);
        r.header=wm::parse_header(r.header_bytes);
        auto derived=wm::derived_attributes(r.header);r.derived=derived.size();
        r.attributes=std::move(derived);r.attributes.insert(r.attributes.end(),r.header.attributes.begin(),r.header.attributes.end());
    }catch(const Failure& f){return f.code;}
    catch(const std::invalid_argument&){return ns_invalid_data;}
    catch(const std::bad_alloc&){return e_outofmemory;}
    r.editing=true;return 0;
}
// IWMMetadataEditor::Flush 的寫回：重組標頭；能以 Padding Object 補足原大小就只覆寫標頭，否則先搬移標頭之後的內容（變大時由後往前、
// 變小時由前往後，每次 1 MiB），再寫入標頭、更新 File Properties 的檔案大小，變小時截斷檔尾。
std::uint32_t flush_editor(WmReader& r){
    try{
        const std::span<const wm::Attribute> stored(r.attributes.data()+r.derived,r.attributes.size()-r.derived);
        const auto old_size=r.header_bytes.size();
        auto bytes=wm::rebuild_header(r.header_bytes,r.header,stored,r.changes,old_size);
        const auto write=[&](std::span<const std::uint8_t> data,std::uint64_t at)->std::uint32_t{
            while(!data.empty()){
                const auto written=r.file->write(data,at);if(written.error || !written.bytes || written.bytes>data.size())return ns_file_write;
                data=data.subspan(static_cast<std::size_t>(written.bytes));at+=written.bytes;
            }
            return 0;};
        if(bytes.size()!=old_size){
            bytes=wm::rebuild_header(r.header_bytes,r.header,stored,r.changes,0);
            if(bytes.size()>64U*1024U*1024U)return e_outofmemory; // 超過本引擎開啟標頭的上限，寫回後無法再讀取
            const auto total=r.file->current_size();if(total<old_size)return ns_invalid_data;
            r.size=total;const auto tail=total-old_size;
            const bool grow=bytes.size()>old_size;const std::uint64_t shift=grow?bytes.size()-old_size:old_size-bytes.size();
            if(grow && shift>UINT64_MAX-total)return e_outofmemory;
            wm::patch_file_size(bytes,grow?total+shift:total-shift);
            std::vector<std::uint8_t> chunk(static_cast<std::size_t>(std::min<std::uint64_t>(tail,1U<<20)));
            for(std::uint64_t moved=0;moved<tail;){
                const auto length=static_cast<std::size_t>(std::min<std::uint64_t>(chunk.size(),tail-moved));
                const auto from=grow?old_size+(tail-moved-length):old_size+moved;
                const std::span<std::uint8_t> piece(chunk.data(),length);r.read(from,piece);
                if(const auto status=write(piece,grow?from+shift:from-shift))return status;
                moved+=length;
            }
            if(const auto status=write(bytes,0))return status;
            if(!grow && r.file->truncate(total-shift))return ns_file_write;
        }else if(const auto status=write(bytes,0))return status;
        (void)r.file->flush();
        return 0;
    }catch(const Failure& f){return f.code;}
    catch(const std::invalid_argument&){return ns_invalid_data;}
    catch(const std::bad_alloc&){return e_outofmemory;}
}
// r.file 或 r.bytes 與 r.size 已設定：解析標頭與封包配置並建立輸出。
std::uint32_t open_reader(WmReader& r){
    try{
        std::array<std::uint8_t,30> head{};if(r.size<30)return ns_invalid_data;r.read(0,head);
        if(!mf::asf_signature(head))return ns_invalid_data;
        const auto header_size=mf::asf_detail::le(head,16,8);if(header_size<30 || header_size>r.size || header_size>64U*1024U*1024U)return ns_invalid_data;
        std::vector<std::uint8_t> header(static_cast<std::size_t>(header_size));r.read(0,header);
        r.header=wm::parse_header(header);
        if(r.header.protected_content)return ns_protected_content;
        r.movie=mf::read_asf_movie(r.size,[&r](std::uint64_t at,std::span<std::uint8_t> bytes){r.read(at,bytes);});
    }catch(const Failure& f){return f.code;}
    catch(const std::invalid_argument&){return ns_invalid_data;}
    r.attributes=wm::derived_attributes(r.header);r.attributes.insert(r.attributes.end(),r.header.attributes.begin(),r.header.attributes.end());
    for(std::size_t n=0;n<r.movie->streams.size();++n){
        const auto& stream=r.movie->streams[n];WmOutput o;o.stream=n;
        o.decodable=stream.video?media::video_decoder_available(stream.fourcc):media::audio_decoder_available(stream.format_tag);
        o.format=default_format(stream,o.decodable);
        for(const auto& info:output_settings){std::vector<std::uint8_t> value(attr_size(info.type),0);if(info.name==u"SoftwareScaling")value[0]=1;o.settings.emplace(std::u16string(info.name),std::move(value));}
        r.outputs.push_back(std::move(o));
    }
    default_selection(r);apply_selection(r);r.demux.reset(0);
    return 0;
}
std::uint32_t map_open_error(std::uint32_t error){return error==2 || error==3?ns_file_not_found:0x80070000U|(error&0xffffU);}
// 客體路徑 → 宿主 UTF-8。孤立的代理字元無法轉換時回空值（ERROR_INVALID_NAME），不以替代字元改開另一個檔名。
std::optional<std::string> host_path(const std::u16string& path){try{return utf16_to_utf8(path);}catch(const std::invalid_argument&){return std::nullopt;}}
// 「<配置>://」形式的位址。
bool url_form(std::u16string_view path){
    const auto at=path.find(u"://");if(at==std::u16string_view::npos || at<2)return false;
    return std::all_of(path.begin(),path.begin()+static_cast<std::ptrdiff_t>(at),[](char16_t c){return (c>=u'a' && c<=u'z') || (c>=u'A' && c<=u'Z') || (c>=u'0' && c<=u'9') || c==u'+' || c==u'-' || c==u'.';});
}
std::u16string lower(std::u16string_view text){std::u16string out(text);for(auto& c:out)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c-u'A'+u'a');return out;}
// 非同步讀取器：遞送執行緒依序處理的通知。每則通知帶著所屬工作階段的回呼，Close 之後再 Open 也不會送錯對象。
struct WmNotice {
    bool time{};                               // true：IWMReaderCallbackAdvanced::OnTime(at)；false：IWMStatusCallback::OnStatus
    std::uint32_t status{},hr{},type{};std::vector<std::uint8_t> value;std::uint64_t at{};
    bool silent{},release{};                   // silent：不呼叫回呼；release：處理後釋放 callback／advanced 的參考
    std::uint64_t callback{},advanced{},context{};
};
struct WmAsync {
    std::uint64_t callback{},advanced{},context{};        // 目前工作階段的 IWMReaderCallback／IWMReaderCallbackAdvanced（各持有一個參考）與 Open 的 pvContext
    std::uint64_t event{};bool thread{},released{};       // 喚醒事件（自動重設）、遞送執行緒存活、物件已最終 Release
    std::deque<WmNotice> notices;
    bool running{},paused{},positioned{},segment{};       // Start 後遞送中、暫停、有目前位置（Stop 後沒有）、Start 指定了長度
    float rate{1};std::uint64_t start_context{},duration{},generation{};
    std::int64_t media_base{};std::uint64_t clock_base{}; // 媒體時間＝media_base＋（時鐘−clock_base）×rate
    bool user_clock{},time_pending{};std::optional<std::int64_t> target; // 應用程式提供時鐘：DeliverTime 的目標與待送的 OnTime
    std::uint64_t lateness{};std::set<std::size_t> dataloss;             // NotifyLateDelivery：追上前略過遲到的非關鍵視訊樣本；下一個樣本標 WM_SF_DATALOSS
    std::int64_t delivered_end{};                                         // 定位以來已交付樣本的最晚結束時間（Broadcast 或 Play Duration 偏短時的內容長度下限）
    bool manual_selection{},selection_callbacks{},log_client_id{};
    std::set<std::uint32_t> allocate_outputs;std::set<std::uint16_t> allocate_streams;
    std::uint32_t play_mode{};std::u16string url;std::vector<std::array<std::u16string,3>> log; // WMT_PLAY_MODE、Open 的網址、AddLogParam 項目
};
// 目前的媒體時間（100 奈秒）；暫停、停止與應用程式提供時鐘時停在 media_base。
std::int64_t media_position(const WmAsync& a,std::uint64_t clock){
    if(!a.running || a.paused || a.user_clock || clock<=a.clock_base)return a.media_base;
    const auto elapsed=static_cast<double>(clock-a.clock_base)*static_cast<double>(a.rate);
    return elapsed>=static_cast<double>(INT64_MAX)-static_cast<double>(a.media_base)?INT64_MAX:a.media_base+static_cast<std::int64_t>(elapsed);
}
// 檔案內容的長度（100 奈秒，已扣除 Preroll）。Broadcast 檔案的 Play Duration 無效，長度為 0（與衍生屬性、ASF 解析器相同）。
std::int64_t media_length(const WmReader& r){
    if(r.header.flags&1U)return 0;
    const auto preroll=r.header.preroll_time();const auto length=r.header.play_duration>preroll?r.header.play_duration-preroll:0;
    return length>static_cast<std::uint64_t>(INT64_MAX)?INT64_MAX:static_cast<std::int64_t>(length);
}
// file 配置的網址轉成本機路徑（file:///C:/a%20b.wmv → C:\\a b.wmv；file://server/share/x → \\\\server\\share\\x）；其他配置回空值，非網址原樣回傳。
std::optional<std::u16string> file_url_path(std::u16string_view url){
    if(!url_form(url))return std::u16string(url);
    if(url.size()<7 || lower(url.substr(0,7))!=u"file://")return std::nullopt;
    auto rest=url.substr(7);std::u16string prefix;
    if(lower(rest.substr(0,std::min<std::size_t>(rest.size(),10)))==u"localhost/")rest.remove_prefix(9);
    if(rest.size()>=3 && rest[0]==u'/' && rest[2]==u':')rest.remove_prefix(1);
    else if(!rest.empty() && rest[0]!=u'/')prefix=u"\\\\";
    std::u16string out=prefix;std::string pending;
    const auto hex=[](char16_t c)->int{if(c>=u'0' && c<=u'9')return c-u'0';if(c>=u'a' && c<=u'f')return c-u'a'+10;if(c>=u'A' && c<=u'F')return c-u'A'+10;return -1;};
    const auto flush=[&]{if(!pending.empty()){out+=utf8_to_utf16_lossy(pending);pending.clear();}};
    for(std::size_t n=0;n<rest.size();++n){
        if(rest[n]==u'%' && n+2<rest.size() && hex(rest[n+1])>=0 && hex(rest[n+2])>=0){pending.push_back(static_cast<char>(hex(rest[n+1])*16+hex(rest[n+2])));n+=2;continue;}
        flush();out.push_back(rest[n]==u'/'?u'\\':rest[n]);
    }
    flush();return out;
}
}
struct WmvcoreState {
    std::map<std::uint64_t,std::shared_ptr<WmReader>> readers;   // 物件基底（IWMSyncReader）→ 狀態
    struct Props {std::uint32_t references{1};MediaType type;std::u16string connection;bool input{};};
    std::map<std::uint64_t,Props> props;                          // IWMOutputMediaProps（讀取器）／IWMInputMediaProps（寫入器，input）
    struct Config : wm::StreamSettings {std::uint32_t references{1};};
    std::map<std::uint64_t,Config> configs;                       // IWMStreamConfig／2／3（基底）＋IWMMediaProps／IWMVideoMediaProps（基底＋指標寬）
    struct Buffer {std::uint32_t references{1},length{},maximum{};};
    std::map<std::uint64_t,Buffer> buffers;                       // INSSBuffer；資料在物件位址＋16
    struct Mutex : wm::ExclusionSettings {std::uint32_t references{1};};
    std::map<std::uint64_t,Mutex> exclusions;                     // IWMMutualExclusion／2
    struct Sharing : wm::SharingSettings {std::uint32_t references{1};};
    std::map<std::uint64_t,Sharing> sharings;                     // IWMBandwidthSharing
    struct Priority {std::uint32_t references{1};std::vector<wm::PriorityRecord> records;};
    std::map<std::uint64_t,Priority> priorities;                  // IWMStreamPrioritization
    // 可編輯的 IWMProfile／2／3：串流設定為複本；exclusions／sharings／priority 是設定檔持有參考的物件位址。
    struct Profile {std::uint32_t references{1},version{0x00090000};std::u16string name,description;std::vector<wm::StreamSettings> streams;
                    std::vector<std::uint64_t> exclusions,sharings;std::uint64_t priority{};};
    std::map<std::uint64_t,Profile> profiles;
    struct Manager {std::uint32_t references{1},version{0x00040000};std::uint16_t language{0x0409};}; // 系統設定檔版本預設 WMT_VER_4_0、語言 en-US
    std::map<std::uint64_t,Manager> managers;                     // IWMProfileManager／2（基底）＋IWMProfileManagerLanguage（基底＋指標寬）
    std::map<std::uint64_t,std::shared_ptr<WmAsync>> async;      // 非同步讀取器（物件基底 → 回呼與遞送狀態；同時登錄在 readers）
    std::map<std::uint64_t,std::pair<std::shared_ptr<WmReader>,std::shared_ptr<WmAsync>>> starting; // 遞送執行緒啟動代號 → 狀態
    std::uint64_t next_token{1};
    // 備份還原物件：props 依加入順序（GetPropByIndex 的索引）；busy 時有一個作業尚未送出 WMT_BACKUPRESTORE_END。
    struct Backup {std::uint32_t references{1};std::vector<std::pair<std::u16string,std::u16string>> props;bool busy{},cancel{},restore{},released{};std::uint64_t generation{};};
    std::map<std::uint64_t,std::shared_ptr<Backup>> backups;    // 物件基底（IWMLicenseBackup）→ 狀態
    struct BackupJob {std::shared_ptr<Backup> backup;std::uint64_t callback{};bool restore{};};
    std::map<std::uint64_t,BackupJob> backup_jobs;                // 備份還原遞送執行緒啟動代號 → 作業
    // 寫入器（WMCreateWriter）：info 是 IWMHeaderInfo3 的狀態（同一基底也登錄在 readers）；inputs 依設定檔串流順序（每條串流一個輸入，
    // raw 為 SetInputProps(NULL)、type 為空值時是串流本身的格式）；sinks 為持有參考的接收端（本引擎的檔案接收端或客體 IWMWriterSink），
    // file_sink 是 SetOutputFilename 建立的那一個。queue 依序存放待交付的標頭、資料單元、結束通知與放開接收端；同一時間只有一個呼叫
    // 在交付（delivering），其他執行緒的呼叫只排入佇列。status 記錄第一個交付失敗（EndWriting 回報）。
    struct Delivery {enum class Kind {Header,Data,End,Release} kind{};std::vector<std::uint8_t> bytes;std::vector<std::uint64_t> sinks;};
    struct Writer {
        std::uint32_t references{1};std::shared_ptr<WmReader> info;std::optional<wm::ProfileSettings> profile;
        struct Input {bool raw{};std::optional<MediaType> type;std::vector<std::tuple<std::u16string,std::uint32_t,std::vector<std::uint8_t>>> settings;};
        std::vector<Input> inputs;std::vector<std::uint64_t> sinks;std::uint64_t file_sink{};
        bool writing{},live{},delivering{};std::uint32_t tolerance{3000},status{};
        std::unique_ptr<wm::AsfMuxer> mux;wm::MuxContent content;
        struct Stats {std::uint64_t samples{},bytes{},first{UINT64_MAX},last{};};std::map<std::uint16_t,Stats> stats;
        std::deque<Delivery> queue;
    };
    std::map<std::uint64_t,std::shared_ptr<Writer>> writers;     // 物件基底（IWMWriter）→ 狀態
    // IWMWriterSink／IWMWriterFileSink：header 為目前的標頭（Header Object 接續 Data Object 開頭）、data 為已寫入的資料單元位元組數。
    struct FileSink {std::uint32_t references{1};std::shared_ptr<HostFile> file;std::vector<std::uint8_t> header;std::uint64_t data{};wm::AsfIndexer indexer;bool indexed{};};
    std::map<std::uint64_t,std::shared_ptr<FileSink>> file_sinks;
    std::map<std::string_view,std::uint64_t> vtables;
};

// 寫入器的檔案接收端：標頭寫在檔頭、資料單元依序接在標頭之後；收到大小不同的標頭時先搬移已寫入的資料（變大時由後往前、變小時由前
// 往後，每次 1 MiB）。OnEndWriting 依封包建立 Simple Index 接在資料之後，修正標頭的檔案大小、封包數與 Data Object 大小後寫回並關閉。
std::uint32_t sink_write(HostFile& file,std::span<const std::uint8_t> data,std::uint64_t at){
    while(!data.empty()){
        const auto written=file.write(data,at);if(written.error || !written.bytes || written.bytes>data.size())return ns_file_write;
        data=data.subspan(static_cast<std::size_t>(written.bytes));at+=written.bytes;
    }
    return 0;
}
std::uint32_t sink_header(WmvcoreState::FileSink& k,std::span<const std::uint8_t> bytes){
    if(!k.file)return asf_invalid_state;
    std::vector<std::uint8_t> header(bytes.begin(),bytes.end());
    try{wm::ensure_data_prefix(header);}catch(const std::invalid_argument&){return ns_invalid_data;}
    const std::uint64_t old_size=k.header.size(),new_size=header.size();
    if(k.data && old_size!=new_size){
        std::vector<std::uint8_t> chunk(static_cast<std::size_t>(std::min<std::uint64_t>(k.data,1U<<20)));const bool grow=new_size>old_size;
        for(std::uint64_t moved=0;moved<k.data;){
            const auto size=std::min<std::uint64_t>(chunk.size(),k.data-moved);const auto from=grow?k.data-moved-size:moved; // 資料區內的位移
            const std::span<std::uint8_t> part(chunk.data(),static_cast<std::size_t>(size));
            for(std::size_t got=0;got<part.size();){
                const auto r=k.file->read(part.subspan(got),old_size+from+got);if(r.error || !r.bytes || r.bytes>part.size()-got)return ns_file_write;
                got+=static_cast<std::size_t>(r.bytes);
            }
            if(const auto status=sink_write(*k.file,part,new_size+from))return status;
            moved+=size;
        }
    }
    if(const auto status=sink_write(*k.file,header,0))return status;
    if(new_size<old_size && k.file->truncate(new_size+k.data))return ns_file_write;
    k.header=std::move(header);
    try{k.indexer.header(k.header);k.indexed=true;}catch(const std::invalid_argument&){k.indexed=false;}
    return 0;
}
std::uint32_t sink_data(WmvcoreState::FileSink& k,std::span<const std::uint8_t> bytes){
    if(!k.file || k.header.empty())return asf_invalid_state;
    if(const auto status=sink_write(*k.file,bytes,k.header.size()+k.data))return status;
    k.data+=bytes.size();if(k.indexed)k.indexer.packet(bytes);
    return 0;
}
std::uint32_t sink_end(WmvcoreState::FileSink& k){
    if(!k.file)return 0;
    std::uint32_t status=0;
    if(!k.header.empty()){
        std::vector<std::uint8_t> index;
        if(k.indexed){
            try{index=k.indexer.index(k.indexer.play_duration(k.header));auto header=k.header;k.indexer.finish(header,k.data,index.size());k.header=std::move(header);}
            catch(const std::invalid_argument&){index.clear();}
        }
        const auto end=k.header.size()+k.data;
        status=sink_write(*k.file,k.header,0);
        if(!status && !index.empty())status=sink_write(*k.file,index,end);
        if(!status && k.file->truncate(end+index.size()))status=ns_file_write;
    }
    if(k.file->flush() && !status)status=ns_file_write;
    k.file.reset();k.header.clear();k.data=0;k.indexer=wm::AsfIndexer{};k.indexed=false;
    return status;
}
std::uint32_t deliver_file_sink(WmvcoreState::FileSink& k,const WmvcoreState::Delivery& d){
    using Kind=WmvcoreState::Delivery::Kind;
    if(d.kind==Kind::Header)return sink_header(k,d.bytes);
    if(d.kind==Kind::Data)return sink_data(k,d.bytes);
    if(d.kind==Kind::End)return sink_end(k);
    return 0;
}
// 寫入一個樣本（WriteSample／WriteStreamSample）：duration 為空值時由串流格式推算（音訊依平均位元組率、視訊依平均每幀時間）；關鍵畫面：
// 未壓縮視訊每幀都是，壓縮視訊依 WM_SF_CLEANPOINT，其他串流一律是。完成的封包排入交付佇列。
std::uint32_t writer_sample(WmvcoreState::Writer& w,std::uint16_t number,std::uint64_t time,std::optional<std::uint64_t> duration,std::uint32_t flags,std::span<const std::uint8_t> data){
    if(!w.writing || !w.mux)return asf_invalid_state;
    const auto* stream=w.mux->find(number);if(!stream)return e_invalidarg;
    const bool key=!stream->video || (flags&1U) || raw_video(*stream);
    std::uint64_t length=duration.value_or(0);
    if(!duration){
        if(stream->type==mf::asf_detail::audio_media){if(const auto rate=get32(stream->specific,8))length=static_cast<std::uint64_t>(data.size())*10000000U/rate;}
        else if(stream->video)length=stream->frame_time;
    }
    std::vector<std::vector<std::uint8_t>> packets;
    try{w.mux->write(number,time,length,key,data,packets);}catch(const std::invalid_argument&){return ns_invalid_data;}
    auto& st=w.stats[number];++st.samples;st.bytes+=data.size();st.first=std::min(st.first,time);st.last=std::max(st.last,time>UINT64_MAX-length?UINT64_MAX:time+length);
    for(auto& packet:packets)w.queue.push_back(WmvcoreState::Delivery{WmvcoreState::Delivery::Kind::Data,std::move(packet),w.sinks});
    return 0;
}
// 寫入器的協程工作：先執行前置步驟（AddRef 客體接收端；讀取客體 INSSBuffer 後寫入樣本或交給檔案接收端），再在沒有其他呼叫交付時
// 交付佇列。
struct WriterJob {
    std::uint32_t result{};bool begin{},report{};      // 呼叫的回傳值；BeginWriting（交付失敗時回到設定狀態）；EndWriting（回報交付失敗）
    std::uint64_t add_ref{};                             // 要 AddRef 的客體接收端
    std::uint64_t clear{};bool added{};                  // 暫存區配置失敗時：清為 NULL 的輸出（GetSink）、從清單移除 add_ref（AddSink）
    std::uint64_t buffer{};std::uint16_t number{};std::uint64_t time{};std::optional<std::uint64_t> duration;std::uint32_t flags{}; // 客體 INSSBuffer 與樣本參數
    std::uint64_t sink{};bool header{};                  // 客體 INSSBuffer 交給檔案接收端（OnHeader／OnDataUnit）
};
std::uint32_t finish_writer_job(WmvcoreState::Writer& w,const WriterJob& job,std::uint32_t result){
    if(!w.status || (!job.begin && !job.report))return result;
    const auto status=w.status;w.status=0;
    if(job.begin){w.writing=false;w.mux.reset();w.info->locked=false;}
    return status;
}
std::span<const WindowsServiceDescriptor> wmvcore_service_descriptors(){
    static constexpr WindowsServiceDescriptor rows[]{
        {"wmvcore.dll","WMCheckURLExtension",1},{"wmvcore.dll","WMCheckURLScheme",1},{"wmvcore.dll","WMIsContentProtected",2},
        {"wmvcore.dll","WMCreateSyncReader",3,0,0,0x2},
        {"wmvcore.dll","WMCreateReader",3,0,0,0x2},{"wmvcore.dll","WMCreateProfileManager",1},{"wmvcore.dll","WMCreateEditor",1},{"wmvcore.dll","WMCreateBackupRestorer",2},{"wmvcore.dll","WMCreateWriter",2},
        {"internal-wm-sync-reader","QueryInterface",3},{"internal-wm-sync-reader","AddRef",1},{"internal-wm-sync-reader","Release",1},
        {"internal-wm-sync-reader","Open",2},{"internal-wm-sync-reader","Close",1},{"internal-wm-sync-reader","SetRange",3,0x6},
        {"internal-wm-sync-reader","SetRangeByFrame",4,0xc,0,0x2},{"internal-wm-sync-reader","GetNextSample",8,0,0,0x2},
        {"internal-wm-sync-reader","SetStreamsSelected",4,0,0,0x2},{"internal-wm-sync-reader","GetStreamSelected",3,0,0,0x2},
        {"internal-wm-sync-reader","SetReadStreamSamples",3,0,0,0x6},{"internal-wm-sync-reader","GetReadStreamSamples",3,0,0,0x2},
        {"internal-wm-sync-reader","GetOutputSetting",6,0,0,0x2},{"internal-wm-sync-reader","SetOutputSetting",6,0,0,0x2a},
        {"internal-wm-sync-reader","GetOutputCount",2},{"internal-wm-sync-reader","GetOutputProps",3,0,0,0x2},{"internal-wm-sync-reader","SetOutputProps",3,0,0,0x2},
        {"internal-wm-sync-reader","GetOutputFormatCount",3,0,0,0x2},{"internal-wm-sync-reader","GetOutputFormat",4,0,0,0x6},
        {"internal-wm-sync-reader","GetOutputNumberForStream",3,0,0,0x2},{"internal-wm-sync-reader","GetStreamNumberForOutput",3,0,0,0x2},
        {"internal-wm-sync-reader","GetMaxOutputSampleSize",3,0,0,0x2},{"internal-wm-sync-reader","GetMaxStreamSampleSize",3,0,0,0x2},
        {"internal-wm-sync-reader","OpenStream",2},
        {"internal-wm-reader-profile","QueryInterface",3},{"internal-wm-reader-profile","AddRef",1},{"internal-wm-reader-profile","Release",1},
        {"internal-wm-reader-profile","GetVersion",2},{"internal-wm-reader-profile","GetName",3},{"internal-wm-reader-profile","SetName",2},
        {"internal-wm-reader-profile","GetDescription",3},{"internal-wm-reader-profile","SetDescription",2},{"internal-wm-reader-profile","GetStreamCount",2},
        {"internal-wm-reader-profile","GetStream",3,0,0,0x2},{"internal-wm-reader-profile","GetStreamByNumber",3,0,0,0x2},{"internal-wm-reader-profile","RemoveStream",2},
        {"internal-wm-reader-profile","RemoveStreamByNumber",2,0,0,0x2},{"internal-wm-reader-profile","AddStream",2},{"internal-wm-reader-profile","ReconfigStream",2},
        {"internal-wm-reader-profile","CreateNewStream",3},{"internal-wm-reader-profile","GetMutualExclusionCount",2},{"internal-wm-reader-profile","GetMutualExclusion",3,0,0,0x2},
        {"internal-wm-reader-profile","RemoveMutualExclusion",2},{"internal-wm-reader-profile","AddMutualExclusion",2},{"internal-wm-reader-profile","CreateNewMutualExclusion",2},
        {"internal-wm-reader-header","QueryInterface",3},{"internal-wm-reader-header","AddRef",1},{"internal-wm-reader-header","Release",1},
        {"internal-wm-reader-header","GetAttributeCount",3,0,0,0x2},{"internal-wm-reader-header","GetAttributeByIndex",8,0,0,0x2},{"internal-wm-reader-header","GetAttributeByName",6},
        {"internal-wm-reader-header","SetAttribute",6,0,0,0x2a},{"internal-wm-reader-header","GetMarkerCount",2},{"internal-wm-reader-header","GetMarker",5,0,0,0x2},
        {"internal-wm-reader-header","AddMarker",3,0x4},{"internal-wm-reader-header","RemoveMarker",2,0,0,0x2},{"internal-wm-reader-header","GetScriptCount",2},
        {"internal-wm-reader-header","GetScript",7,0,0,0x2},{"internal-wm-reader-header","AddScript",4,0x8},{"internal-wm-reader-header","RemoveScript",2,0,0,0x2},
        {"internal-wm-reader-header","GetCodecInfoCount",2},{"internal-wm-reader-header","GetCodecInfo",9,0,0,0x2},
        {"internal-wm-reader-header","GetAttributeCountEx",3,0,0,0x2},{"internal-wm-reader-header","GetAttributeIndices",6,0,0,0x2},
        {"internal-wm-reader-header","GetAttributeByIndexEx",9,0,0,0x6},{"internal-wm-reader-header","ModifyAttribute",7,0,0,0x5e},
        {"internal-wm-reader-header","AddAttribute",8,0,0,0xb2},{"internal-wm-reader-header","DeleteAttribute",3,0,0,0x6},{"internal-wm-reader-header","AddCodecInfo",6,0,0,0x18},
        {"internal-wm-output-props","QueryInterface",3},{"internal-wm-output-props","AddRef",1},{"internal-wm-output-props","Release",1},
        {"internal-wm-output-props","GetType",2},{"internal-wm-output-props","GetMediaType",3},{"internal-wm-output-props","SetMediaType",2},
        {"internal-wm-output-props","GetStreamGroupName",3},{"internal-wm-output-props","GetConnectionName",3},
        {"internal-wm-stream-config","QueryInterface",3},{"internal-wm-stream-config","AddRef",1},{"internal-wm-stream-config","Release",1},
        {"internal-wm-stream-config","GetStreamType",2},{"internal-wm-stream-config","GetStreamNumber",2},{"internal-wm-stream-config","SetStreamNumber",2,0,0,0x2},
        {"internal-wm-stream-config","GetStreamName",3},{"internal-wm-stream-config","SetStreamName",2},{"internal-wm-stream-config","GetConnectionName",3},
        {"internal-wm-stream-config","SetConnectionName",2},{"internal-wm-stream-config","GetBitrate",2},{"internal-wm-stream-config","SetBitrate",2,0,0,0x2},
        {"internal-wm-stream-config","GetBufferWindow",2},{"internal-wm-stream-config","SetBufferWindow",2,0,0,0x2},
        {"internal-wm-config-props","QueryInterface",3},{"internal-wm-config-props","AddRef",1},{"internal-wm-config-props","Release",1},
        {"internal-wm-config-props","GetType",2},{"internal-wm-config-props","GetMediaType",3},{"internal-wm-config-props","SetMediaType",2},
        {"internal-wm-buffer","QueryInterface",3},{"internal-wm-buffer","AddRef",1},{"internal-wm-buffer","Release",1},
        {"internal-wm-buffer","GetLength",2},{"internal-wm-buffer","SetLength",2,0,0,0x2},{"internal-wm-buffer","GetMaxLength",2},
        {"internal-wm-buffer","GetBuffer",2},{"internal-wm-buffer","GetBufferAndLength",3},
        {"internal-wm-exclusion","QueryInterface",3},{"internal-wm-exclusion","AddRef",1},{"internal-wm-exclusion","Release",1},
        {"internal-wm-exclusion","GetStreams",3},{"internal-wm-exclusion","AddStream",2,0,0,0x2},{"internal-wm-exclusion","RemoveStream",2,0,0,0x2},
        {"internal-wm-exclusion","GetType",2},{"internal-wm-exclusion","SetType",2},
        {"internal-wm-reader","QueryInterface",3},{"internal-wm-reader","AddRef",1},{"internal-wm-reader","Release",1},
        {"internal-wm-reader","Open",4},{"internal-wm-reader","Close",1},{"internal-wm-reader","GetOutputCount",2},
        {"internal-wm-reader","GetOutputProps",3,0,0,0x2},{"internal-wm-reader","SetOutputProps",3,0,0,0x2},{"internal-wm-reader","GetOutputFormatCount",3,0,0,0x2},
        {"internal-wm-reader","GetOutputFormat",4,0,0,0x6},{"internal-wm-reader","Start",5,0x6},{"internal-wm-reader","Stop",1},
        {"internal-wm-reader","Pause",1},{"internal-wm-reader","Resume",1},
        {"internal-wm-reader-advanced","QueryInterface",3},{"internal-wm-reader-advanced","AddRef",1},{"internal-wm-reader-advanced","Release",1},
        {"internal-wm-reader-advanced","SetUserProvidedClock",2,0,0,0x2},{"internal-wm-reader-advanced","GetUserProvidedClock",2},{"internal-wm-reader-advanced","DeliverTime",2,0x2},
        {"internal-wm-reader-advanced","SetManualStreamSelection",2,0,0,0x2},{"internal-wm-reader-advanced","GetManualStreamSelection",2},
        {"internal-wm-reader-advanced","SetStreamsSelected",4,0,0,0x2},{"internal-wm-reader-advanced","GetStreamSelected",3,0,0,0x2},
        {"internal-wm-reader-advanced","SetReceiveSelectionCallbacks",2,0,0,0x2},{"internal-wm-reader-advanced","GetReceiveSelectionCallbacks",2},
        {"internal-wm-reader-advanced","SetReceiveStreamSamples",3,0,0,0x6},{"internal-wm-reader-advanced","GetReceiveStreamSamples",3,0,0,0x2},
        {"internal-wm-reader-advanced","SetAllocateForOutput",3,0,0,0x6},{"internal-wm-reader-advanced","GetAllocateForOutput",3,0,0,0x2},
        {"internal-wm-reader-advanced","SetAllocateForStream",3,0,0,0x6},{"internal-wm-reader-advanced","GetAllocateForStream",3,0,0,0x2},
        {"internal-wm-reader-advanced","GetStatistics",2},{"internal-wm-reader-advanced","SetClientInfo",2},
        {"internal-wm-reader-advanced","GetMaxOutputSampleSize",3,0,0,0x2},{"internal-wm-reader-advanced","GetMaxStreamSampleSize",3,0,0,0x2},
        {"internal-wm-reader-advanced","NotifyLateDelivery",2,0x2},
        {"internal-wm-reader-advanced","SetPlayMode",2,0,0,0x2},{"internal-wm-reader-advanced","GetPlayMode",2},{"internal-wm-reader-advanced","GetBufferProgress",3},
        {"internal-wm-reader-advanced","GetDownloadProgress",4},{"internal-wm-reader-advanced","GetSaveAsProgress",2},{"internal-wm-reader-advanced","SaveFileAs",2},
        {"internal-wm-reader-advanced","GetProtocolName",3},{"internal-wm-reader-advanced","StartAtMarker",5,0x4,0,0x2},
        {"internal-wm-reader-advanced","GetOutputSetting",6,0,0,0x2},{"internal-wm-reader-advanced","SetOutputSetting",6,0,0,0x2a},
        {"internal-wm-reader-advanced","Preroll",4,0x6},{"internal-wm-reader-advanced","SetLogClientID",2,0,0,0x2},{"internal-wm-reader-advanced","GetLogClientID",2},
        {"internal-wm-reader-advanced","StopBuffering",1},{"internal-wm-reader-advanced","OpenStream",4},
        {"internal-wm-reader-advanced","StopNetStreaming",1},{"internal-wm-reader-advanced","StartAtPosition",7,0,0,0x12},
        {"internal-wm-reader-advanced","GetLanguageCount",3,0,0,0x2},{"internal-wm-reader-advanced","GetLanguage",5,0,0,0x6},
        {"internal-wm-reader-advanced","GetMaxSpeedFactor",2},{"internal-wm-reader-advanced","IsUsingFastCache",2},{"internal-wm-reader-advanced","AddLogParam",4},
        {"internal-wm-reader-advanced","SendLogParams",1},{"internal-wm-reader-advanced","CanSaveFileAs",2},{"internal-wm-reader-advanced","CancelSaveFileAs",1},
        {"internal-wm-reader-advanced","GetURL",3},
        {"internal-wm-reader-negotiation","QueryInterface",3},{"internal-wm-reader-negotiation","AddRef",1},{"internal-wm-reader-negotiation","Release",1},
        {"internal-wm-reader-negotiation","TryOutputProps",3,0,0,0x2},
        {"internal-wm-async-delivery","Run",1},
        // IWMStreamConfig2／3、IWMVideoMediaProps、IWMMutualExclusion2：接在各自家族既有方法之後（方法表依描述元順序）。
        {"internal-wm-stream-config","GetTransportType",2},{"internal-wm-stream-config","SetTransportType",2,0,0,0x2},
        {"internal-wm-stream-config","AddDataUnitExtension",5,0,0x2,0x14},{"internal-wm-stream-config","GetDataUnitExtensionCount",2},
        {"internal-wm-stream-config","GetDataUnitExtension",6,0,0,0x2},{"internal-wm-stream-config","RemoveAllDataUnitExtensions",1},
        {"internal-wm-stream-config","GetLanguage",3},{"internal-wm-stream-config","SetLanguage",2},
        {"internal-wm-config-props","GetMaxKeyFrameSpacing",2},{"internal-wm-config-props","SetMaxKeyFrameSpacing",2,0x2},
        {"internal-wm-config-props","GetQuality",2},{"internal-wm-config-props","SetQuality",2,0,0,0x2},
        {"internal-wm-exclusion","GetName",3},{"internal-wm-exclusion","SetName",2},{"internal-wm-exclusion","GetRecordCount",2},
        {"internal-wm-exclusion","AddRecord",1},{"internal-wm-exclusion","RemoveRecord",2,0,0,0x2},{"internal-wm-exclusion","GetRecordName",4,0,0,0x2},
        {"internal-wm-exclusion","SetRecordName",3,0,0,0x2},{"internal-wm-exclusion","GetStreamsForRecord",4,0,0,0x2},
        {"internal-wm-exclusion","AddStreamForRecord",3,0,0,0x6},{"internal-wm-exclusion","RemoveStreamForRecord",3,0,0,0x6},
        {"internal-wm-bandwidth-sharing","QueryInterface",3},{"internal-wm-bandwidth-sharing","AddRef",1},{"internal-wm-bandwidth-sharing","Release",1},
        {"internal-wm-bandwidth-sharing","GetStreams",3},{"internal-wm-bandwidth-sharing","AddStream",2,0,0,0x2},{"internal-wm-bandwidth-sharing","RemoveStream",2,0,0,0x2},
        {"internal-wm-bandwidth-sharing","GetType",2},{"internal-wm-bandwidth-sharing","SetType",2},
        {"internal-wm-bandwidth-sharing","GetBandwidth",3},{"internal-wm-bandwidth-sharing","SetBandwidth",3,0,0,0x6},
        {"internal-wm-prioritization","QueryInterface",3},{"internal-wm-prioritization","AddRef",1},{"internal-wm-prioritization","Release",1},
        {"internal-wm-prioritization","GetPriorityRecords",3},{"internal-wm-prioritization","SetPriorityRecords",3,0,0,0x4},
        {"internal-wm-profile","QueryInterface",3},{"internal-wm-profile","AddRef",1},{"internal-wm-profile","Release",1},
        {"internal-wm-profile","GetVersion",2},{"internal-wm-profile","GetName",3},{"internal-wm-profile","SetName",2},
        {"internal-wm-profile","GetDescription",3},{"internal-wm-profile","SetDescription",2},{"internal-wm-profile","GetStreamCount",2},
        {"internal-wm-profile","GetStream",3,0,0,0x2},{"internal-wm-profile","GetStreamByNumber",3,0,0,0x2},{"internal-wm-profile","RemoveStream",2},
        {"internal-wm-profile","RemoveStreamByNumber",2,0,0,0x2},{"internal-wm-profile","AddStream",2},{"internal-wm-profile","ReconfigStream",2},
        {"internal-wm-profile","CreateNewStream",3},{"internal-wm-profile","GetMutualExclusionCount",2},{"internal-wm-profile","GetMutualExclusion",3,0,0,0x2},
        {"internal-wm-profile","RemoveMutualExclusion",2},{"internal-wm-profile","AddMutualExclusion",2},{"internal-wm-profile","CreateNewMutualExclusion",2},
        {"internal-wm-profile","GetProfileID",2},{"internal-wm-profile","GetStorageFormat",2},{"internal-wm-profile","SetStorageFormat",2,0,0,0x2},
        {"internal-wm-profile","GetBandwidthSharingCount",2},{"internal-wm-profile","GetBandwidthSharing",3,0,0,0x2},{"internal-wm-profile","RemoveBandwidthSharing",2},
        {"internal-wm-profile","AddBandwidthSharing",2},{"internal-wm-profile","CreateNewBandwidthSharing",2},{"internal-wm-profile","GetStreamPrioritization",2},
        {"internal-wm-profile","SetStreamPrioritization",2},{"internal-wm-profile","RemoveStreamPrioritization",1},{"internal-wm-profile","CreateNewStreamPrioritization",2},
        {"internal-wm-profile","GetExpectedPacketCount",3,0x2},
        {"internal-wm-profile-manager","QueryInterface",3},{"internal-wm-profile-manager","AddRef",1},{"internal-wm-profile-manager","Release",1},
        {"internal-wm-profile-manager","CreateEmptyProfile",3,0,0,0x2},{"internal-wm-profile-manager","LoadProfileByID",3},
        {"internal-wm-profile-manager","LoadProfileByData",3},{"internal-wm-profile-manager","SaveProfile",4},
        {"internal-wm-profile-manager","GetSystemProfileCount",2},{"internal-wm-profile-manager","LoadSystemProfile",3,0,0,0x2},
        {"internal-wm-profile-manager","GetSystemProfileVersion",2},{"internal-wm-profile-manager","SetSystemProfileVersion",2,0,0,0x2},
        {"internal-wm-profile-manager-language","QueryInterface",3},{"internal-wm-profile-manager-language","AddRef",1},{"internal-wm-profile-manager-language","Release",1},
        {"internal-wm-profile-manager-language","GetUserLanguageID",2},{"internal-wm-profile-manager-language","SetUserLanguageID",2,0,0,0x2},
        {"internal-wm-editor","QueryInterface",3},{"internal-wm-editor","AddRef",1},{"internal-wm-editor","Release",1},
        {"internal-wm-editor","Open",2},{"internal-wm-editor","Close",1},{"internal-wm-editor","Flush",1},{"internal-wm-editor","OpenEx",4,0,0,0xc},
        {"internal-wm-license-backup","QueryInterface",3},{"internal-wm-license-backup","AddRef",1},{"internal-wm-license-backup","Release",1},
        {"internal-wm-license-backup","BackupLicenses",3,0,0,0x2},{"internal-wm-license-backup","CancelLicenseBackup",1},
        {"internal-wm-license-restore","QueryInterface",3},{"internal-wm-license-restore","AddRef",1},{"internal-wm-license-restore","Release",1},
        {"internal-wm-license-restore","RestoreLicenses",3,0,0,0x2},{"internal-wm-license-restore","CancelLicenseRestore",1},
        {"internal-wm-backup-props","QueryInterface",3},{"internal-wm-backup-props","AddRef",1},{"internal-wm-backup-props","Release",1},
        {"internal-wm-backup-props","GetPropCount",2},{"internal-wm-backup-props","GetPropByIndex",7,0,0,0x2},{"internal-wm-backup-props","GetPropByName",5},
        {"internal-wm-backup-props","SetProp",5,0,0,0x14},{"internal-wm-backup-props","RemoveProp",2},{"internal-wm-backup-props","RemoveAllProps",1},
        {"internal-wm-backup-delivery","Run",1},
        {"internal-wm-input-props","QueryInterface",3},{"internal-wm-input-props","AddRef",1},{"internal-wm-input-props","Release",1},
        {"internal-wm-input-props","GetType",2},{"internal-wm-input-props","GetMediaType",3},{"internal-wm-input-props","SetMediaType",2},
        {"internal-wm-input-props","GetConnectionName",3},{"internal-wm-input-props","GetGroupName",3},
        {"internal-wm-writer","QueryInterface",3},{"internal-wm-writer","AddRef",1},{"internal-wm-writer","Release",1},
        {"internal-wm-writer","SetProfileByID",2},{"internal-wm-writer","SetProfile",2},{"internal-wm-writer","SetOutputFilename",2},
        {"internal-wm-writer","GetInputCount",2},{"internal-wm-writer","GetInputProps",3,0,0,0x2},{"internal-wm-writer","SetInputProps",3,0,0,0x2},
        {"internal-wm-writer","GetInputFormatCount",3,0,0,0x2},{"internal-wm-writer","GetInputFormat",4,0,0,0x6},
        {"internal-wm-writer","BeginWriting",1},{"internal-wm-writer","EndWriting",1},{"internal-wm-writer","AllocateSample",3,0,0,0x2},
        {"internal-wm-writer","WriteSample",5,0x4,0,0xa},{"internal-wm-writer","Flush",1},
        {"internal-wm-writer-advanced","QueryInterface",3},{"internal-wm-writer-advanced","AddRef",1},{"internal-wm-writer-advanced","Release",1},
        {"internal-wm-writer-advanced","GetSinkCount",2},{"internal-wm-writer-advanced","GetSink",3,0,0,0x2},{"internal-wm-writer-advanced","AddSink",2},
        {"internal-wm-writer-advanced","RemoveSink",2},{"internal-wm-writer-advanced","WriteStreamSample",7,0x14,0,0x2a},
        {"internal-wm-writer-advanced","SetLiveSource",2,0,0,0x2},{"internal-wm-writer-advanced","IsRealTime",2},{"internal-wm-writer-advanced","GetWriterTime",2},
        {"internal-wm-writer-advanced","GetStatistics",3,0,0,0x2},{"internal-wm-writer-advanced","SetSyncTolerance",2,0,0,0x2},
        {"internal-wm-writer-advanced","GetSyncTolerance",2},
        {"internal-wm-writer-advanced","GetInputSetting",6,0,0,0x2},{"internal-wm-writer-advanced","SetInputSetting",6,0,0,0x2a},
        {"internal-wm-writer-advanced","GetStatisticsEx",3,0,0,0x2},{"internal-wm-writer-advanced","SetNonBlocking",1},
        {"internal-wm-file-sink","QueryInterface",3},{"internal-wm-file-sink","AddRef",1},{"internal-wm-file-sink","Release",1},
        {"internal-wm-file-sink","OnHeader",2},{"internal-wm-file-sink","IsRealTime",2},{"internal-wm-file-sink","AllocateDataUnit",3,0,0,0x2},
        {"internal-wm-file-sink","OnDataUnit",2},{"internal-wm-file-sink","OnEndWriting",1},{"internal-wm-file-sink","Open",2},
    };
    return rows;
}

std::optional<std::uint32_t> WindowsServices::invoke_wmvcore(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const auto name=service.symbol;const auto family=service.family;
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto done=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    if(!wmvcore_)wmvcore_=std::make_shared<WmvcoreState>();
    auto& s=*wmvcore_;
    const auto u32=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
    const auto u16=[&](unsigned i){return static_cast<std::uint16_t>(arg(i));};
    const auto load16=[&](std::uint64_t p){return static_cast<std::uint16_t>(memory.load(GuestAddress{p},16));};
    const auto load32=[&](std::uint64_t p){return static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));};
    const auto store16=[&](std::uint64_t p,std::uint64_t v){memory.store(GuestAddress{p},16,v&0xffffU);};
    const auto store32=[&](std::uint64_t p,std::uint64_t v){memory.store(GuestAddress{p},32,v&0xffffffffU);};
    const auto store64=[&](std::uint64_t p,std::uint64_t v){memory.store(GuestAddress{p},64,v);};
    const auto load64=[&](std::uint64_t p){return memory.load(GuestAddress{p},64);};
    // 喚醒非同步讀取器的遞送執行緒（自動重設事件）。
    const auto wake=[&](const WmAsync& a){if(const auto event=runtime_.wait_objects.find(a.event);event!=runtime_.wait_objects.end() && event->second.kind==WaitObject::Kind::Event)event->second.set_signal(true);};
    const auto store_pointer=[&](std::uint64_t p,std::uint64_t v){memory.store(GuestAddress{p},bits,v);};
    const auto writable=[&](std::uint64_t p,std::size_t size){if(p)memory.check(GuestAddress{p},size,Access::Write);};
    const auto read_id=[&](std::uint64_t p){Id out{};memory.read(GuestAddress{p},out);return out;};
    const auto write_id=[&](std::uint64_t p,const Id& value){memory.write(GuestAddress{p},value);};
    const auto write_text=[&](std::uint64_t p,std::u16string_view text){
        std::vector<std::uint8_t> bytes;bytes.reserve(text.size()*2+2);
        for(const auto c:text){bytes.push_back(static_cast<std::uint8_t>(c));bytes.push_back(static_cast<std::uint8_t>(c>>8));}
        bytes.push_back(0);bytes.push_back(0);memory.write(GuestAddress{p},bytes);};
    // 兩段式字串輸出：buffer 為 NULL 時只回報所需字元數（含結尾 0）；count 是 16-bit 或 32-bit 的字元數。
    const auto text_out=[&](std::u16string_view text,std::uint64_t buffer,std::uint64_t count,bool word)->std::uint32_t{
        if(!count)return e_invalidarg;const std::uint64_t needed=text.size()+1;if(word && needed>0xffffU)return e_unexpected;
        const auto put=[&](std::uint64_t v){if(word)store16(count,v);else store32(count,v);};
        if(!buffer){put(needed);return 0;}
        const std::uint64_t capacity=word?load16(count):load32(count);
        if(capacity<needed){put(needed);return asf_buffer_too_small;}
        write_text(buffer,text);put(needed);return 0;};
    // 超過上限的字串截斷（不丟出例外）；需要拒絕過長輸入的呼叫端以上限＋1 讀取後自行檢查。
    const auto read_text=[&](std::uint64_t p,std::size_t limit){return read_utf16_truncated(memory,GuestAddress{p},limit);};
    // 同一家族共用的方法表；各家族方法依描述元順序排列。
    const auto vtable=[&](std::string_view kind)->std::uint64_t{
        if(const auto found=s.vtables.find(kind);found!=s.vtables.end())return found->second;
        std::vector<std::string_view> methods;for(const auto& entry:wmvcore_service_descriptors())if(entry.family==kind)methods.push_back(entry.symbol);
        const auto table=runtime_allocate(memory,{},methods.size()*unit);if(!table)return 0;
        for(std::size_t i=0;i<methods.size();++i)store_pointer(table+i*unit,resolve(kind,methods[i]).value);
        s.vtables.emplace(kind,table);return table;};
    // 物件只含方法表指標（多介面物件依序排列各介面的方法表指標）。
    const auto create=[&](std::initializer_list<std::string_view> kinds,std::uint64_t extra)->std::uint64_t{
        std::vector<std::uint64_t> tables;for(const auto kind:kinds){const auto table=vtable(kind);if(!table)return 0;tables.push_back(table);}
        const auto base=allocate_heap(memory,std::max<std::uint64_t>(tables.size()*unit,extra?16U+extra:0U));if(!base)return 0;
        for(std::size_t i=0;i<tables.size();++i)store_pointer(base+i*unit,tables[i]);
        return base;};
    const auto write_media_type=[&](std::uint64_t p,const MediaType& type){
        const std::uint64_t size=x86_?72:88;
        std::vector<std::uint8_t> block(static_cast<std::size_t>(size),0);
        std::copy(type.major.begin(),type.major.end(),block.begin());std::copy(type.subtype.begin(),type.subtype.end(),block.begin()+16);
        block[32]=type.fixed;block[36]=type.temporal;for(unsigned n=0;n<4;++n)block[40+n]=static_cast<std::uint8_t>(type.sample_size>>(n*8));
        std::copy(type.format_type.begin(),type.format_type.end(),block.begin()+44);
        const std::size_t count_at=x86_?64:72,pointer_at=x86_?68:80;const auto count=static_cast<std::uint32_t>(type.format.size());
        for(unsigned n=0;n<4;++n)block[count_at+n]=static_cast<std::uint8_t>(count>>(n*8));
        const auto format_pointer=type.format.empty()?0U:p+size;for(unsigned n=0;n<unit;++n)block[pointer_at+n]=static_cast<std::uint8_t>(format_pointer>>(n*8));
        memory.write(GuestAddress{p},block);if(!type.format.empty())memory.write(GuestAddress{p+size},type.format);};
    // GetMediaType(pType, pcbType)：兩段式，緩衝區為 WM_MEDIA_TYPE 接續格式資料。
    const auto media_type_out=[&](const MediaType& type,std::uint64_t out,std::uint64_t count)->std::uint32_t{
        if(!count)return e_invalidarg;const auto needed=static_cast<std::uint32_t>((x86_?72U:88U)+type.format.size());
        if(!out){store32(count,needed);return 0;}
        if(load32(count)<needed){store32(count,needed);return asf_buffer_too_small;}
        write_media_type(out,type);store32(count,needed);return 0;};
    const auto read_media_type=[&](std::uint64_t p)->std::optional<MediaType>{
        MediaType out;out.major=read_id(p);out.subtype=read_id(p+16);out.fixed=load32(p+32);out.temporal=load32(p+36);out.sample_size=load32(p+40);out.format_type=read_id(p+44);
        const auto count=load32(p+(x86_?64U:72U));const auto pointer=memory.load(GuestAddress{p+(x86_?68U:80U)},bits);
        if(count>1024U*1024U || (count && !pointer))return std::nullopt;
        out.format.resize(count);if(count)memory.read(GuestAddress{pointer},out.format);
        return out;};
    const auto create_props=[&](MediaType type,std::u16string connection,std::uint64_t out)->std::uint32_t{
        const auto object=create({"internal-wm-output-props"},0);if(!object)return e_outofmemory;
        s.props.emplace(object,WmvcoreState::Props{1,std::move(type),std::move(connection)});store_pointer(out,object);return 0;};
    // 讀取器標頭中的串流 → 串流設定（壓縮媒體型別、位元率、緩衝時間（沒有時用 Preroll）、可靠傳輸、資料單元延伸、語言）。
    const auto stream_settings=[&](const WmReader& r,const wm::StreamFormat& stream){
        wm::StreamSettings out;out.type=compressed_type(stream);out.major=out.type.major;out.number=stream.number;out.bitrate=stream.bitrate;
        out.buffer_window=stream.buffer_window?stream.buffer_window:static_cast<std::uint32_t>(std::min<std::uint64_t>(r.header.preroll,UINT32_MAX));
        out.transport=stream.reliable?1:0;out.extensions=stream.extensions;if(stream.language<r.header.languages.size())out.language=r.header.languages[stream.language];
        return out;};
    // 新的串流設定物件（複本）。
    const auto create_config=[&](wm::StreamSettings settings,std::uint64_t out)->std::uint32_t{
        const auto object=create({"internal-wm-stream-config","internal-wm-config-props"},0);if(!object)return e_outofmemory;
        WmvcoreState::Config config;static_cast<wm::StreamSettings&>(config)=std::move(settings);s.configs.emplace(object,std::move(config));store_pointer(out,object);return 0;};
    const auto config_for=[&](const WmReader& r,const wm::StreamFormat& stream,std::uint64_t out){return create_config(stream_settings(r,stream),out);};
    // QueryInterface：interfaces 為（IID 清單, 介面指標）。
    const auto query=[&](std::initializer_list<std::pair<std::initializer_list<Id>,std::uint64_t>> interfaces,std::uint32_t& references)->std::uint32_t{
        if(!arg(2))return e_pointer;store_pointer(arg(2),0);if(!arg(1))return e_pointer;const auto requested=read_id(arg(1));
        for(const auto& [iids,pointer]:interfaces)for(const auto& iid:iids)if(iid==requested){++references;store_pointer(arg(2),pointer);return 0;}
        return e_nointerface;};

    // SetOutputProps／TryOutputProps 共用：輸出屬性物件（s.props 中）的媒體型別換成輸出格式；不支援的型別回空值。
    const auto output_format_for=[&](const WmReader& r,const WmOutput& out,const MediaType& type)->std::optional<OutputFormat>{
        const auto& stream=r.stream_of(out);
        if(!out.decodable){
            const auto* raw=r.header.find(stream.number);const auto expected=raw?compressed_type(*raw):MediaType{};
            if(type.major==expected.major && type.subtype==expected.subtype){OutputFormat format;format.compressed=true;return format;}
            return std::nullopt;
        }
        return parse_output(type,stream);
    };

    if(family=="wmvcore.dll"){
        if(name=="WMCheckURLExtension"){
            if(!arg(0))return done(e_invalidarg);
            auto path=read_text(arg(0),32767);
            if(url_form(path))if(const auto cut=path.find_first_of(u"?#");cut!=std::u16string::npos)path.resize(cut);
            const auto slash=path.find_last_of(u"\\/");const auto dot=path.find_last_of(u'.');
            if(dot==std::u16string::npos || (slash!=std::u16string::npos && dot<slash))return done(ns_invalid_name);
            const auto extension=lower(std::u16string_view(path).substr(dot));
            for(const auto known:{u".asf",u".wm",u".wma",u".wmv",u".dvr-ms"})if(extension==known)return done(0);
            return done(ns_invalid_name);
        }
        if(name=="WMCheckURLScheme"){
            if(!arg(0))return done(e_invalidarg);
            auto scheme=lower(read_text(arg(0),32767));if(const auto colon=scheme.find(u':');colon!=std::u16string::npos)scheme.resize(colon);
            return done(scheme==u"file"?0U:ns_invalid_name);
        }
        if(name=="WMIsContentProtected"){
            if(!arg(0) || !arg(1))return done(e_invalidarg);
            writable(arg(1),4);store32(arg(1),0);
            const auto path=read_text(arg(0),32768);if(path.empty())return done(e_invalidarg);if(path.size()>32767)return done(win32_name_too_long);
            const auto host=host_path(path);if(!host)return done(win32_invalid_name);
            auto opened=filesystem_.open_host(*host,0x80000000U,3,0,1);if(opened.error || !opened.file)return done(map_open_error(opened.error?opened.error:2));
            WmReader probe;probe.file=opened.file;probe.size=opened.file->current_size();
            try{
                std::array<std::uint8_t,30> head{};if(probe.size<30)return done(1);probe.read(0,head);if(!mf::asf_signature(head))return done(1);
                const auto header_size=mf::asf_detail::le(head,16,8);if(header_size<30 || header_size>probe.size || header_size>64U*1024U*1024U)return done(1);
                std::vector<std::uint8_t> header(static_cast<std::size_t>(header_size));probe.read(0,header);
                const bool protected_content=wm::parse_header(header).protected_content;store32(arg(1),protected_content?1:0);
                return done(protected_content?0U:1U);
            }catch(const Failure& f){return done(f.code);}
            catch(const std::invalid_argument&){return done(1);} // 不是有效的 ASF 檔案：不可能受 Windows Media DRM 保護。
        }
        if(name=="WMCreateSyncReader"){
            // (pUnkCert（保留，忽略）, dwRights（非 DRM 內容為 0）, IWMSyncReader**)
            if(!arg(2))return done(e_pointer);store_pointer(arg(2),0);
            const auto base=create({"internal-wm-sync-reader","internal-wm-reader-profile","internal-wm-reader-header"},0);if(!base)return done(e_outofmemory);
            s.readers.emplace(base,std::make_shared<WmReader>());store_pointer(arg(2),base);return done(0);
        }
        if(name=="WMCreateReader"){
            // (pUnkCert（保留，忽略）, dwRights（非 DRM 內容為 0）, IWMReader**)
            if(!arg(2))return done(e_pointer);store_pointer(arg(2),0);
            const auto base=create({"internal-wm-reader","internal-wm-reader-profile","internal-wm-reader-header","internal-wm-reader-advanced","internal-wm-reader-negotiation"},0);
            if(!base)return done(e_outofmemory);
            s.readers.emplace(base,std::make_shared<WmReader>());s.async.emplace(base,std::make_shared<WmAsync>());store_pointer(arg(2),base);return done(0);
        }
        if(name=="WMCreateBackupRestorer"){
            // (IUnknown* pCallback, IWMLicenseBackup**)：pCallback 不保留（狀態只送給 BackupLicenses／RestoreLicenses 指定的回呼）。
            if(!arg(1))return done(e_pointer);store_pointer(arg(1),0);
            const auto base=create({"internal-wm-license-backup","internal-wm-license-restore","internal-wm-backup-props"},0);if(!base)return done(e_outofmemory);
            s.backups.emplace(base,std::make_shared<WmvcoreState::Backup>());store_pointer(arg(1),base);return done(0);
        }
        if(name=="WMCreateEditor"){
            // (IWMMetadataEditor**)：物件版面 [IWMMetadataEditor2, （保留，不經 QueryInterface 提供）, IWMHeaderInfo3]，與讀取器共用 IWMHeaderInfo 的位置。
            if(!arg(0))return done(e_pointer);store_pointer(arg(0),0);
            const auto base=create({"internal-wm-editor","internal-wm-reader-profile","internal-wm-reader-header"},0);if(!base)return done(e_outofmemory);
            auto editor=std::make_shared<WmReader>();editor->editor=true;s.readers.emplace(base,std::move(editor));store_pointer(arg(0),base);return done(0);
        }
        if(name=="WMCreateWriter"){
            // (pUnkCert（保留，忽略）, IWMWriter**)：物件版面 [IWMWriter, IWMWriterAdvanced3, IWMHeaderInfo3]；IWMHeaderInfo3 與讀取器、中繼資料編輯器共用。
            if(!arg(1))return done(e_pointer);store_pointer(arg(1),0);
            const auto base=create({"internal-wm-writer","internal-wm-writer-advanced","internal-wm-reader-header"},0);if(!base)return done(e_outofmemory);
            auto info=std::make_shared<WmReader>();info->editor=info->editing=info->writer=true;
            auto writer=std::make_shared<WmvcoreState::Writer>();writer->info=info;
            s.readers.emplace(base,std::move(info));s.writers.emplace(base,std::move(writer));store_pointer(arg(1),base);return done(0);
        }
        if(name=="WMCreateProfileManager"){
            // (IWMProfileManager**)：同一物件以 QueryInterface 另提供 IWMProfileManager2 與 IWMProfileManagerLanguage。
            if(!arg(0))return done(e_pointer);store_pointer(arg(0),0);
            const auto base=create({"internal-wm-profile-manager","internal-wm-profile-manager-language"},0);if(!base)return done(e_outofmemory);
            s.managers.emplace(base,WmvcoreState::Manager{});store_pointer(arg(0),base);return done(0);
        }
        return done(e_notimpl);
    }

    // IWMHeaderInfo 的最終 Release 可能是寫入器交付協程完成後的重入（寫入器在協程開始前已移除，無法再判定為寫入器）：先取走續行。
    if(family=="internal-wm-reader-header" && name=="Release" && service_callback::completed(this,threads_.current,service.symbol,state))
        return nested_continuation(state,memory,service.symbol,[](GuestState&,GuestMemory&)->service_callback::Task<std::optional<std::uint32_t>>{throw HostCallFault("服務續行重播不應重新建立");});
    // 寫入器的 IWMHeaderInfo3 共用 internal-wm-reader-header 家族；IUnknown 方法改由寫入器處理（wm_writer_services.inc），其餘沿用讀取器。
    const bool writer_unknown=family=="internal-wm-reader-header" && (name=="QueryInterface" || name=="AddRef" || name=="Release") &&
        arg(0)>=2U*unit && s.writers.count(arg(0)-2U*unit)!=0;
    if(!writer_unknown && (family=="internal-wm-sync-reader" || family=="internal-wm-reader-profile" || family=="internal-wm-reader-header" ||
       family=="internal-wm-reader" || family=="internal-wm-reader-advanced" || family=="internal-wm-reader-negotiation" || family=="internal-wm-editor")){
        // 物件版面：同步讀取器 [IWMSyncReader, IWMProfile, IWMHeaderInfo3]；非同步讀取器 [IWMReader, IWMProfile, IWMHeaderInfo3,
        // IWMReaderAdvanced4, IWMReaderTypeNegotiation]；中繼資料編輯器 [IWMMetadataEditor2, （保留）, IWMHeaderInfo3]。
        const auto offset=family=="internal-wm-sync-reader" || family=="internal-wm-reader" || family=="internal-wm-editor"?0U:family=="internal-wm-reader-profile"?unit:
            family=="internal-wm-reader-header"?2U*unit:family=="internal-wm-reader-advanced"?3U*unit:4U*unit;
        // 開啟協程完成後的重入：先取走自己的續行再查物件（物件可能已在開啟期間被最終 Release），回傳協程寫好的結果。
        if(((family=="internal-wm-reader" && name=="Open") || (family=="internal-wm-reader-advanced" && name=="OpenStream") ||
            (family=="internal-wm-sync-reader" && name=="OpenStream")) && service_callback::completed(this,threads_.current,service.symbol,state))
            return nested_continuation(state,memory,service.symbol,[](GuestState&,GuestMemory&)->service_callback::Task<std::optional<std::uint32_t>>{throw HostCallFault("服務續行重播不應重新建立");});
        const auto base=arg(0)-offset;const auto found=s.readers.find(base);
        if(found==s.readers.end())return done(name=="AddRef" || name=="Release"?0U:e_unexpected);
        const auto holder=found->second;auto& r=*holder;
        const auto async_found=s.async.find(base);const auto async_holder=async_found!=s.async.end()?async_found->second:std::shared_ptr<WmAsync>{};
        // 方法表與物件種類必須相符（編輯器只有 IWMMetadataEditor 與 IWMHeaderInfo；讀取器沒有 IWMMetadataEditor）。
        if(r.editor?family!="internal-wm-editor" && family!="internal-wm-reader-header":
           family=="internal-wm-editor" || ((family=="internal-wm-sync-reader")==static_cast<bool>(async_holder) && family!="internal-wm-reader-profile" && family!="internal-wm-reader-header"))
            return done(name=="AddRef" || name=="Release"?0U:e_unexpected);
        if(name=="QueryInterface"){
            if(r.editor)return done(query({{{iid_unknown,iid_metadata_editor,iid_metadata_editor2},base},{{iid_header_info,iid_header_info2,iid_header_info3},base+2*unit}},r.references));
            if(async_holder)return done(query({{{iid_unknown,iid_reader},base},{{iid_profile},base+unit},{{iid_header_info,iid_header_info2,iid_header_info3},base+2*unit},
                {{iid_reader_advanced,iid_reader_advanced2,iid_reader_advanced3,iid_reader_advanced4},base+3*unit},{{iid_type_negotiation},base+4*unit}},r.references));
            return done(query({{{iid_unknown,iid_sync_reader},base},{{iid_profile},base+unit},{{iid_header_info,iid_header_info2,iid_header_info3},base+2*unit}},r.references));
        }
        if(name=="AddRef")return done(++r.references);
        if(name=="Release"){
            if(--r.references)return done(r.references);
            if(async_holder){
                // 最終 Release：要求遞送執行緒結束；尚未關閉的工作階段只歸還回呼的參考，不再送 OnStatus。
                auto& a=*async_holder;a.released=true;a.running=false;++a.generation;
                if(a.callback || a.advanced){a.notices.push_back(WmNotice{false,0,0,0,{},0,true,true,a.callback,a.advanced,a.context});a.callback=a.advanced=0;}
                if(!r.opening)r.close();
                wake(a);
                // 沒有遞送執行緒（CreateThread 失敗後未再開啟）時由這裡關閉喚醒事件；開啟中則由開啟協程處理。
                if(!a.thread && a.event && !r.opening){const auto event=a.event;a.event=0;(void)nested_service(state,memory,"kernel32.dll","CloseHandle",{event});}
                s.async.erase(async_found);
            }
            s.readers.erase(found);(void)free_heap(memory,base,state);return done(0);
        }
        const auto output_index=[&](std::uint32_t n)->std::optional<std::size_t>{if(!r.open() || n>=r.outputs.size())return std::nullopt;return n;};

        if(family=="internal-wm-editor"){
            if(name=="Open" || name=="OpenEx"){
                // Open(pwszFilename)：先以讀寫、不共用開啟；唯讀檔案改以唯讀開啟（修改後 Flush 回 NS_E_FILE_WRITE）。
                // OpenEx(pwszFilename, dwDesiredAccess, dwShareMode)：GENERIC_READ 必須指定 FILE_SHARE_READ 及／或 FILE_SHARE_DELETE；要求寫入時
                // 不能共用（GENERIC_WRITE 單獨指定時同樣以讀寫開啟，以便讀取標頭）。
                if(!arg(1))return done(e_pointer);
                const bool ex=name=="OpenEx";std::uint32_t access=0xc0000000U,share=0;
                if(ex){
                    access=u32(2);share=u32(3);
                    if(!access || (access&~0xc0000000U))return done(e_invalidarg);
                    if(access&0x40000000U){if(share)return done(e_invalidarg);access=0xc0000000U;}
                    else if(!share || (share&~5U))return done(e_invalidarg);
                }
                if(r.editing)return done(ns_invalid_request);
                const auto path=read_text(arg(1),32768);
                const auto host=!path.empty() && path.size()<=32767 && !url_form(path)?host_path(path):std::nullopt;
                if(!host)return done(ns_file_open_failed);
                std::shared_ptr<HostFile> file;bool can_write=(access&0x40000000U)!=0;
                if(auto opened=filesystem_.open_host(*host,access,3,0,share);!opened.error && opened.file)file=opened.file;
                else if(!ex){if(auto fallback=filesystem_.open_host(*host,0x80000000U,3,0,1);!fallback.error && fallback.file){file=fallback.file;can_write=false;}}
                if(!file)return done(ns_file_open_failed);
                r.close();r.file=std::move(file);r.size=r.file->current_size();r.writable=can_write;
                const auto status=open_editor(r);if(status)r.close();
                return done(status);
            }
            if(name=="Close"){r.close();return done(0);} // 不儲存修改；未開啟時同樣回 S_OK
            if(name=="Flush"){
                // 儲存修改後關閉；寫回失敗時保持開啟，可再 Flush 或 Close。
                if(!r.editing)return done(asf_invalid_state);
                if(r.changes.attributes || r.changes.markers || r.changes.scripts || r.changes.codecs){
                    if(!r.writable)return done(ns_file_write);
                    if(const auto status=flush_editor(r))return done(status);
                }
                r.close();return done(0);
            }
            return done(e_notimpl);
        }

        if(family=="internal-wm-reader" || family=="internal-wm-reader-advanced" || family=="internal-wm-reader-negotiation"){
            auto& a=*async_holder;
            const auto post=[&](std::uint32_t status,std::uint32_t hr,std::uint32_t type,std::vector<std::uint8_t> value){
                a.notices.push_back(WmNotice{false,status,hr,type,std::move(value),0,false,false,a.callback,a.advanced,a.context});};
            // float 參數：x86 在堆疊槽；x64 前四個在 XMM0～3，其後在堆疊槽的低 32 位元。
            const auto rate_of=[&](unsigned i){
                std::uint32_t word=u32(i);
                if(!x86_ && i<4){word=0;for(unsigned b=0;b<4;++b)word|=static_cast<std::uint32_t>(state.xmm[i][b])<<(8*b);}
                return std::bit_cast<float>(word);};
            const auto valid_rate=[](float rate){return std::isfinite(rate) && rate>=1.0f && rate<=10.0f;};
            // Start／StartAtMarker／StartAtPosition 共用：start 為空值表示目前位置（WM_START_CURRENTPOSITION）。
            const auto playback=[&](std::optional<std::int64_t> start,std::uint64_t duration,float rate,std::uint64_t context,bool approximate)->std::uint32_t{
                if(!valid_rate(rate))return ns_invalid_request; // 反向播放未支援
                std::int64_t from=0;
                if(!start){if(!a.positioned)return ns_invalid_request;from=media_position(a,runtime_.clock_ticks);}
                else from=*start;
                // 目前位置（WM_START_CURRENTPOSITION）：暫停中（官方文件：視為跳轉），或有串流已因段落結尾結束時，從目前位置重新定位；
                // 否則只改速率與段落長度，解碼佇列與已取出的樣本照常交付（不遞增世代、不清除資料遺失標記）。
                const bool seek=start || a.paused || r.range_hit;
                if(seek){
                    try{(void)mf::asf_run(mf::asf_seek_async(*r.movie,r.demux,from,[&r](std::uint64_t at,std::span<std::uint8_t> bytes){r.read(at,bytes);return mf::AsfReadReady{};}));}
                    catch(const Failure& f){return f.code;}
                    catch(const std::invalid_argument&){return ns_invalid_data;}
                    apply_selection(r);r.range_hit=false;
                    for(auto& o:r.outputs){if(o.decode)o.decode->reset(true);else o.discontinuity=true;}
                    r.range_start=approximate?0:from;
                    ++a.generation;a.lateness=0;a.dataloss.clear();a.delivered_end=from;
                }
                r.range_end=duration && duration<=static_cast<std::uint64_t>(INT64_MAX-from)?from+static_cast<std::int64_t>(duration):INT64_MAX;
                a.segment=duration!=0;a.duration=duration;a.rate=rate;a.start_context=context;
                a.media_base=from;a.clock_base=runtime_.clock_ticks;a.running=true;a.paused=false;a.positioned=true;
                a.target.reset();a.time_pending=false;
                std::vector<std::uint8_t> value(8);for(unsigned n=0;n<8;++n)value[n]=static_cast<std::uint8_t>(static_cast<std::uint64_t>(from)>>(n*8));
                post(11,0,static_cast<std::uint32_t>(wm::AttrType::Qword),std::move(value)); // WMT_STARTED：pValue 為開始時間（QWORD）
                wake(a);return 0;};

            if(name=="Open" || name=="OpenStream"){
                // Open(pwszURL, pCallback, pvContext)／IWMReaderAdvanced2::OpenStream(pStream, pCallback, pvContext)：非同步，以 WMT_OPENED 回報結果。
                const bool from_stream=name=="OpenStream";
                if(!service_callback::completed(this,threads_.current,service.symbol,state)){
                    if(!arg(1))return done(from_stream?e_pointer:e_invalidarg);if(!arg(2))return done(e_pointer);
                    if(r.open() || r.opening || a.callback || a.advanced || a.released)return done(e_unexpected);
                    std::u16string url;if(!from_stream){url=read_text(arg(1),32768);if(url.empty())return done(e_invalidarg);if(url.size()>32767)return done(win32_name_too_long);}
                    a.url=std::move(url);
                }
                return nested_continuation(state,memory,service.symbol,[this,service,holder,async_holder,from_stream](GuestState& gs,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                    const WindowsCall call(gs,m,service);auto& rr=*holder;auto& aa=*async_holder;
                    const unsigned width=x86_?4U:8U;const auto pointer_bits=static_cast<std::uint8_t>(width*8);
                    const auto method=[&m,width,pointer_bits](std::uint64_t object,unsigned slot){return m.load(GuestAddress{m.load(GuestAddress{object},pointer_bits)+slot*width},pointer_bits);};
                    const auto entry=[this](std::string_view dll,std::string_view target){const auto stub=host_service_stub(dll,target);return stub.value?stub.value:resolve(dll,target).value;};
                    const auto handle_of=[this](std::uint64_t value){return x86_?value&UINT32_MAX:value;};
                    const auto callback=call(2),context=call(3);std::uint64_t advanced=0;
                    constexpr std::uint32_t chunk=1U<<20;
                    // 協程在第一個 co_await 之前同步執行，opening 的互斥不會中斷。例外或取消時由解構子清除 opening、關閉未完成的開啟、
                    // 釋放 scratch，並撤回遞送執行緒尚未取走的啟動代號（此時無法呼叫客體，回呼的參考不歸還）。
                    rr.close();rr.opening=true;
                    struct Opening {WindowsServices& self;WmReader& reader;bool active{true};std::uint64_t token{};
                        void finish(bool ok){reader.opening=false;if(!ok)reader.close();active=false;}
                        ~Opening(){if(token)self.wmvcore_->starting.erase(token);if(active)finish(false);}} guard{*this,rr};
                    struct Scratch {WindowsServices& self;GuestState& state;GuestMemory& memory;std::uint64_t pointer;
                        void release(){if(pointer)(void)self.free_heap(memory,pointer,state);pointer=0;}~Scratch(){release();}} cleanup{*this,gs,m,allocate_heap(m,from_stream?chunk+96U:64U)};
                    const auto scratch=cleanup.pointer;
                    if(!scratch){guard.finish(false);call.return_to(gs,e_outofmemory);co_return std::nullopt;}
                    // 持有回呼的參考，並查詢選用的 IWMReaderCallbackAdvanced。
                    (void)co_await service_callback::call(method(callback,1),{callback});
                    m.write(GuestAddress{scratch},iid_reader_callback_advanced);m.store(GuestAddress{scratch+16},pointer_bits,0);
                    if(!(static_cast<std::uint32_t>(co_await service_callback::call(method(callback,0),{callback,scratch,scratch+16}))&0x80000000U))advanced=m.load(GuestAddress{scratch+16},pointer_bits);
                    // 第一次開啟時建立喚醒事件與遞送執行緒；之後的工作階段沿用。
                    if(!aa.event && !aa.released){
                        const auto event=handle_of(co_await service_callback::call_value(entry("kernel32.dll","CreateEventW"),{0,0,0,0}));
                        if(!aa.released)aa.event=event;else if(event)(void)co_await service_callback::call(entry("kernel32.dll","CloseHandle"),{event});
                    }
                    if(aa.event && !aa.thread && !aa.released){
                        const auto token=wmvcore_->next_token++;wmvcore_->starting.emplace(token,std::make_pair(holder,async_holder));guard.token=token;
                        const auto thread=handle_of(co_await service_callback::call_value(entry("kernel32.dll","CreateThread"),{0,0,resolve("internal-wm-async-delivery","Run").value,token,0,0}));
                        guard.token=0;
                        if(thread){aa.thread=true;(void)co_await service_callback::call(entry("kernel32.dll","CloseHandle"),{thread});}
                        else wmvcore_->starting.erase(token);
                    }
                    std::uint32_t status=0;
                    if(aa.thread && !aa.released){
                        if(aa.play_mode>1)status=ns_invalid_request; // 下載／串流模式不適用本機內容
                        else if(from_stream){
                            // 整個 IStream 讀入宿主記憶體（與同步讀取器的 OpenStream 相同）。
                            try{
                                GuestStreamAccess access{m,call(1),scratch,pointer_bits};
                                const auto info=co_await access.describe();
                                if(info.status&0x80000000U)status=info.status;
                                else if(info.value>(std::uint64_t{2}<<30))status=e_outofmemory;
                                else{
                                    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(info.value));std::uint64_t at=0;
                                    while(at<bytes.size() && !status){
                                        const auto want=static_cast<std::uint32_t>(std::min<std::uint64_t>(chunk,bytes.size()-at));
                                        const auto got=co_await access.transfer(false,at,scratch+96,want);
                                        if(got.status&0x80000000U)status=got.status;
                                        else if(!got.value || got.value>want)status=ns_invalid_data;
                                        else{m.read(GuestAddress{scratch+96},std::span<std::uint8_t>(bytes).subspan(static_cast<std::size_t>(at),static_cast<std::size_t>(got.value)));at+=got.value;}
                                    }
                                    if(!status){rr.bytes=std::move(bytes);rr.size=rr.bytes.size();}
                                }
                            }catch(const Failure& f){status=f.code;}
                            catch(const std::bad_alloc&){status=e_outofmemory;}
                        }else{
                            const auto path=file_url_path(aa.url);
                            if(!path)status=ns_invalid_name; // 網路通訊協定（mms、rtsp、http）不支援
                            else{
                                const auto host=host_path(*path);
                                if(!host)status=win32_invalid_name;
                                else if(auto opened=filesystem_.open_host(*host,0x80000000U,3,0,1);opened.error || !opened.file)status=map_open_error(opened.error?opened.error:2);
                                else{rr.file=opened.file;rr.size=opened.file->current_size();}
                            }
                        }
                        if(!status)status=open_reader(rr);
                        if(status)rr.close();
                    }
                    cleanup.release();guard.finish(!status);
                    if(!aa.thread || aa.released){
                        // 遞送執行緒無法建立，或物件在開啟期間被最終 Release：歸還回呼的參考。已 Release 且沒有遞送執行緒時一併關閉喚醒事件
                        // （CreateThread 失敗但物件仍在時保留事件，供下一次開啟沿用，或由最終 Release 關閉）。
                        rr.close();
                        if(aa.released && !aa.thread && aa.event){const auto event=aa.event;aa.event=0;(void)co_await service_callback::call(entry("kernel32.dll","CloseHandle"),{event});}
                        if(advanced)(void)co_await service_callback::call(method(advanced,2),{advanced});
                        (void)co_await service_callback::call(method(callback,2),{callback});
                        call.return_to(gs,aa.released?e_unexpected:e_outofmemory);co_return std::nullopt;
                    }
                    if(!status && !aa.play_mode)aa.play_mode=1; // 自動選擇 → 本機
                    // WMT_OPENED；開啟失敗時這則通知送出後就歸還回呼的參考（工作階段結束）。
                    aa.notices.push_back(WmNotice{false,1,status,0,{},0,false,status!=0,callback,advanced,context});
                    if(!status){aa.callback=callback;aa.advanced=advanced;aa.context=context;}
                    if(const auto event=runtime_.wait_objects.find(aa.event);event!=runtime_.wait_objects.end() && event->second.kind==WaitObject::Kind::Event)event->second.set_signal(true);
                    call.return_to(gs,0);co_return std::nullopt;
                });
            }
            if(name=="Close"){
                if(!r.open() || r.opening)return done(ns_invalid_request);
                r.close();a.running=a.paused=a.positioned=false;++a.generation;a.target.reset();a.time_pending=false;a.lateness=0;a.dataloss.clear();
                a.allocate_outputs.clear();a.allocate_streams.clear();
                // WMT_CLOSED 送出後歸還這個工作階段的回呼參考。
                a.notices.push_back(WmNotice{false,13,0,0,{},0,false,true,a.callback,a.advanced,a.context});a.callback=a.advanced=0;
                wake(a);return done(0);
            }
            if(name=="Start"){
                // (cnsStart（WM_START_CURRENTPOSITION＝-1）, cnsDuration（0＝到結尾）, fRate, pvContext)
                if(!r.open() || r.opening)return done(e_unexpected);
                const auto start=arg(1);if(start!=UINT64_MAX && start>static_cast<std::uint64_t>(INT64_MAX))return done(e_invalidarg);
                return done(playback(start==UINT64_MAX?std::nullopt:std::optional<std::int64_t>(static_cast<std::int64_t>(start)),arg(2),rate_of(3),arg(4),false));
            }
            if(name=="Stop"){
                if(!r.open() || r.opening)return done(e_unexpected);
                a.running=a.paused=a.positioned=false;++a.generation;a.target.reset();a.time_pending=false;
                post(12,0,0,{});wake(a);return done(0); // WMT_STOPPED；之後不能以目前位置 Start
            }
            if(name=="Pause"){
                if(!r.open() || r.opening)return done(e_unexpected);
                if(a.running && !a.paused){a.media_base=media_position(a,runtime_.clock_ticks);a.paused=true;}
                return done(0);
            }
            if(name=="Resume"){
                if(!r.open() || r.opening)return done(e_unexpected);if(!a.running)return done(ns_invalid_request);
                if(a.paused){a.paused=false;a.clock_base=runtime_.clock_ticks;wake(a);}
                return done(0);
            }
            if(name=="TryOutputProps"){
                if(!r.open())return done(e_unexpected);const auto o=output_index(u32(1));if(!o)return done(e_invalidarg);if(!arg(2))return done(e_pointer);
                const auto props=s.props.find(arg(2));if(props==s.props.end())return done(e_invalidarg);
                return done(output_format_for(r,r.outputs[*o],props->second.type)?0U:ns_invalid_output_format);
            }
            if(name=="SetUserProvidedClock"){
                const bool on=u32(1)!=0;if(on==a.user_clock)return done(0);
                a.media_base=media_position(a,runtime_.clock_ticks);a.clock_base=runtime_.clock_ticks;a.user_clock=on;a.target.reset();a.time_pending=false;
                wake(a);return done(0);
            }
            if(name=="GetUserProvidedClock"){if(!arg(1))return done(e_pointer);store32(arg(1),a.user_clock?1:0);return done(0);}
            if(name=="DeliverTime"){
                // 讀取器交付到 cnsTime 為止的樣本，再呼叫 OnTime；(QWORD)-1 表示交付到結尾。
                if(!a.user_clock)return done(e_unexpected);
                const auto time=arg(1);a.target=time>static_cast<std::uint64_t>(INT64_MAX)?INT64_MAX:static_cast<std::int64_t>(time);a.time_pending=true;
                wake(a);return done(0);
            }
            if(name=="SetManualStreamSelection"){
                // TRUE：所有串流都選取，由 SetStreamsSelected 自行挑選；FALSE：恢復互斥群組的預設選取。
                a.manual_selection=u32(1)!=0;
                if(r.open()){
                    std::vector<bool> before;for(const auto& o:r.outputs)before.push_back(o.selection!=0);
                    for(auto& o:r.outputs)o.selection=2;if(!a.manual_selection)default_selection(r);
                    for(std::size_t n=0;n<r.outputs.size();++n){
                        auto& o=r.outputs[n];if(!o.selection && o.decode)o.decode->reset(false);
                        if(o.selection && !before[n])o.need_key=r.stream_of(o).video; // 重新開啟的視訊從下一個 keyframe 起
                    }
                    apply_selection(r);wake(a);
                }
                return done(0);
            }
            if(name=="GetManualStreamSelection"){if(!arg(1))return done(e_pointer);if(!r.open())return done(ns_invalid_request);store32(arg(1),a.manual_selection?1:0);return done(0);}
            if(name=="SetReceiveSelectionCallbacks"){const bool on=u32(1)!=0;if(on && !a.advanced)return done(e_nointerface);a.selection_callbacks=on;return done(0);}
            if(name=="GetReceiveSelectionCallbacks"){if(!arg(1))return done(e_pointer);store32(arg(1),a.selection_callbacks?1:0);return done(0);}
            if(name=="SetReceiveStreamSamples" || name=="GetReceiveStreamSamples"){
                // 串流樣本（未解碼）改交給 IWMReaderCallbackAdvanced::OnStreamSample，該輸出不再呼叫 OnSample。
                if(!r.open())return done(e_unexpected);const auto o=r.output_for(u16(1));if(!o)return done(e_invalidarg);auto& out=r.outputs[*o];
                if(name=="GetReceiveStreamSamples"){if(!arg(2))return done(e_pointer);store32(arg(2),out.compressed?1:0);return done(0);}
                const bool on=u32(2)!=0;if(on && !a.advanced)return done(e_nointerface);
                if(on!=out.compressed)retarget(r,out,out.format,on);
                return done(0);
            }
            if(name=="SetAllocateForOutput" || name=="GetAllocateForOutput"){
                if(!r.open())return done(e_unexpected);const auto output=u32(1);if(!output_index(output))return done(e_invalidarg);
                if(name=="GetAllocateForOutput"){if(!arg(2))return done(e_pointer);store32(arg(2),a.allocate_outputs.contains(output)?1:0);return done(0);}
                if(u32(2)){if(!a.advanced)return done(e_nointerface);a.allocate_outputs.insert(output);}else a.allocate_outputs.erase(output);
                return done(0);
            }
            if(name=="SetAllocateForStream" || name=="GetAllocateForStream"){
                if(!r.open())return done(e_unexpected);const auto number=u16(1);if(!r.output_for(number))return done(e_invalidarg);
                if(name=="GetAllocateForStream"){if(!arg(2))return done(e_pointer);store32(arg(2),a.allocate_streams.contains(number)?1:0);return done(0);}
                if(u32(2)){if(!a.advanced)return done(e_nointerface);a.allocate_streams.insert(number);}else a.allocate_streams.erase(number);
                return done(0);
            }
            if(name=="GetStatistics"){
                // WM_READER_STATISTICS（24 bytes）：本機內容沒有遺失或修復的封包，品質 100%；已接收封包依目前位置占內容長度的比例計算。
                if(!arg(1) || load32(arg(1))!=24U)return done(e_invalidarg);if(!r.open())return done(ns_invalid_request);
                const auto length=media_length(r);const auto position=std::clamp<std::int64_t>(media_position(a,runtime_.clock_ticks),0,length);
                const auto packets=length?static_cast<std::uint64_t>(static_cast<long double>(r.header.packet_count)*static_cast<long double>(position)/static_cast<long double>(length)):0;
                store32(arg(1)+4,r.header.max_bitrate);store32(arg(1)+8,std::min<std::uint64_t>(packets,UINT32_MAX));store32(arg(1)+12,0);store32(arg(1)+16,0);store16(arg(1)+20,100);
                return done(0);
            }
            if(name=="SetClientInfo"){
                // WM_READER_CLIENTINFO（x86 48、x64 72 bytes）只用於伺服器紀錄；本機內容不送出，只驗證大小與字串長度（各 1024 字元以內）。
                const auto info=arg(1);if(!info || load32(info)!=(x86_?48U:72U))return done(e_invalidarg);
                const auto strings=x86_?std::array<unsigned,5>{4,8,12,28,40}:std::array<unsigned,5>{8,16,24,48,64};
                for(const auto at:strings)if(const auto p=memory.load(GuestAddress{info+at},bits);p && read_text(p,1025).size()>1024)return done(e_invalidarg);
                return done(0);
            }
            if(name=="NotifyLateDelivery"){if(!r.open())return done(e_unexpected);a.lateness=arg(1);return done(0);}
            if(name=="SetPlayMode"){
                // WMT_PLAY_MODE：0 自動選擇、1 本機、2 下載、3 串流；開啟後不能變更。
                if(u32(1)>3)return done(e_invalidarg);if(r.open() || r.opening)return done(ns_invalid_request);a.play_mode=u32(1);return done(0);
            }
            if(name=="GetPlayMode"){if(!arg(1))return done(e_pointer);store32(arg(1),a.play_mode);return done(0);}
            if(name=="GetBufferProgress"){if(!arg(1) || !arg(2))return done(e_pointer);store32(arg(1),0);store64(arg(2),0);return done(0);} // 本機內容不會送 WMT_BUFFERING_START
            if(name=="GetDownloadProgress"){if(!arg(1) || !arg(2) || !arg(3))return done(e_pointer);store32(arg(1),0);store64(arg(2),0);store64(arg(3),0);return done(0);} // 非下載模式全部為 0
            if(name=="GetSaveAsProgress"){if(!arg(1))return done(e_pointer);store32(arg(1),0);return done(0);}
            if(name=="SaveFileAs"){if(!arg(1))return done(e_invalidarg);if(!r.open())return done(asf_invalid_state);return done(ns_invalid_request);} // 只適用下載模式
            if(name=="GetProtocolName"){
                if(!arg(2))return done(e_invalidarg);if(!r.open())return done(asf_invalid_state);
                return done(text_out(r.file?u"File":u"",arg(1),arg(2),false)); // IStream 內容沒有通訊協定：空字串
            }
            if(name=="StartAtMarker"){
                if(!r.open() || r.opening)return done(e_unexpected);if(u16(1)>=r.header.markers.size())return done(e_invalidarg);
                const auto time=r.header.markers[u16(1)].time;
                return done(playback(static_cast<std::int64_t>(std::min<std::uint64_t>(time,static_cast<std::uint64_t>(INT64_MAX))),arg(2),rate_of(3),arg(4),false));
            }
            if(name=="Preroll"){
                // 本機內容不需要預先緩衝：驗證參數即可。
                if(!r.open() || r.opening)return done(e_unexpected);if(!valid_rate(rate_of(3)))return done(ns_invalid_request);return done(0);
            }
            if(name=="SetLogClientID"){a.log_client_id=u32(1)!=0;return done(0);}
            if(name=="GetLogClientID"){if(!arg(1))return done(e_pointer);store32(arg(1),a.log_client_id?1:0);return done(0);}
            if(name=="StopBuffering")return done(0); // 只在緩衝中有作用；本機內容不會緩衝
            if(name=="StopNetStreaming"){
                // 本機內容的資料已全部可用：直接回報 WMT_END_OF_STREAMING，已讀到的樣本照常交付。
                if(!r.open() || r.opening)return done(ns_invalid_request);post(6,0,0,{});wake(a);return done(0);
            }
            if(name=="StartAtPosition"){
                // (wStreamNum, pvOffsetStart, pvDuration, dwOffsetFormat, fRate, pvContext)
                if(!r.open() || r.opening)return done(ns_invalid_request);
                const auto number=u16(1);const auto start_at=arg(2),duration_at=arg(3);const auto format=u32(4);const auto rate=rate_of(5);const auto context=arg(6);
                if(!valid_rate(rate))return done(ns_invalid_request);
                if(!start_at){
                    // 從暫停處繼續（可同時改變速率）；停止狀態或指定了長度都不合法。
                    if(duration_at || !a.running)return done(ns_invalid_request);
                    a.media_base=media_position(a,runtime_.clock_ticks);a.clock_base=runtime_.clock_ticks;a.paused=false;a.rate=rate;a.start_context=context;
                    wake(a);return done(0);
                }
                std::uint64_t start=0,duration=0;
                if(format==0 || format==4){start=load64(start_at);duration=duration_at?load64(duration_at):0;} // 100 奈秒；APPROXIMATE 從前一個關鍵點開始
                else if(format==1){
                    // 影格編號（自 1 起）：以 Extended Stream Properties 的平均每幀時間換算（與 SetRangeByFrame 相同）。
                    if(!number)return done(ns_invalid_request);
                    const auto o=r.output_for(number);if(!o || !r.stream_of(r.outputs[*o]).video || !r.stream_of(r.outputs[*o]).frame_time)return done(ns_invalid_request);
                    const auto frame_time=r.stream_of(r.outputs[*o]).frame_time;const auto frame=load64(start_at);const auto count=duration_at?load64(duration_at):0;
                    if(!frame || frame-1>static_cast<std::uint64_t>(INT64_MAX)/frame_time || count>static_cast<std::uint64_t>(INT64_MAX)/frame_time)return done(ns_invalid_request);
                    start=(frame-1)*frame_time;duration=count*frame_time;
                }else return done(ns_invalid_request); // 播放清單位移只適用伺服器端播放清單；SMPTE 時間碼需要時間碼索引
                if(start>static_cast<std::uint64_t>(INT64_MAX))return done(ns_invalid_request);
                return done(playback(static_cast<std::int64_t>(start),duration,rate,context,format==4));
            }
            if(name=="GetLanguageCount" || name=="GetLanguage"){
                // 每個輸出對應一條串流：串流有語言（Extended Stream Properties 的語言索引）時為 1 種語言。
                const auto o=output_index(u32(1));if(!o)return done(r.open()?e_invalidarg:ns_invalid_request);
                const auto* raw=r.header.find(r.stream_of(r.outputs[*o]).number);const bool has=raw && raw->language<r.header.languages.size();
                if(name=="GetLanguageCount"){if(!arg(2))return done(e_pointer);store16(arg(2),has?1:0);return done(0);}
                if(!has || u16(2))return done(e_invalidarg);
                return done(text_out(r.header.languages[raw->language],arg(3),arg(4),true));
            }
            if(name=="GetMaxSpeedFactor"){if(!arg(1))return done(e_invalidarg);store64(arg(1),std::bit_cast<std::uint64_t>(r.open()?DBL_MAX:0.0));return done(0);} // 本機內容 DBL_MAX
            if(name=="IsUsingFastCache"){if(!arg(1))return done(e_invalidarg);store32(arg(1),0);return done(0);}
            if(name=="AddLogParam"){
                if(!arg(2) || !arg(3))return done(e_invalidarg);
                auto space=arg(1)?read_text(arg(1),1025):std::u16string{};auto key=read_text(arg(2),1025);auto value=read_text(arg(3),1025);
                if(space.size()>1024 || key.size()>1024 || value.size()>1024)return done(e_invalidarg);if(a.log.size()>=4096)return done(e_outofmemory);
                a.log.push_back({std::move(space),std::move(key),std::move(value)});return done(0);
            }
            if(name=="SendLogParams")return done(1); // S_FALSE：不是從遠端伺服器串流，沒有送出
            if(name=="CanSaveFileAs"){if(!arg(1))return done(e_invalidarg);store32(arg(1),0);return done(0);}
            if(name=="CancelSaveFileAs")return done(0);
            if(name=="GetURL"){if(!arg(2))return done(e_invalidarg);return done(text_out(a.url,arg(1),arg(2),false));}
            if(family=="internal-wm-reader-negotiation")return done(e_notimpl);
        }

        // 同步讀取器方法，以及兩種讀取器共用的輸出方法（非同步讀取器的專屬方法已在上面處理）。
        if(family=="internal-wm-sync-reader" || family=="internal-wm-reader" || family=="internal-wm-reader-advanced"){
            if(name=="Open"){
                if(!arg(1))return done(e_invalidarg);if(r.opening)return done(e_unexpected);
                const auto path=read_text(arg(1),32768);if(path.empty())return done(e_invalidarg);if(path.size()>32767)return done(win32_name_too_long);
                if(url_form(path))return done(ns_invalid_name); // 同步讀取器不開啟網址
                const auto host=host_path(path);if(!host)return done(win32_invalid_name);
                auto opened=filesystem_.open_host(*host,0x80000000U,3,0,1);if(opened.error || !opened.file)return done(map_open_error(opened.error?opened.error:2));
                r.close();r.file=opened.file;r.size=opened.file->current_size();
                const auto status=open_reader(r);if(status)r.close();
                return done(status);
            }
            if(name=="OpenStream"){
                // 整個 IStream 在這次呼叫中讀入宿主記憶體（Stat 取大小，自開頭依序 Read），之後不再持有該 IStream。
                if(!service_callback::completed(this,threads_.current,service.symbol,state)){
                    if(!arg(1))return done(e_invalidarg);if(r.opening)return done(e_unexpected);
                }
                return nested_continuation(state,memory,service.symbol,[this,service,holder](GuestState& gs,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                    const WindowsCall call(gs,m,service);const auto stream=call(1);std::uint32_t result=0;
                    // 協程在第一個 co_await 之前同步執行，opening 的互斥不會中斷。例外、取消（回捲越過回呼框架、執行緒結束）
                    // 或續行失敗時，由解構子清除 opening、關閉未完成的開啟並釋放 scratch。
                    holder->close();holder->opening=true;
                    struct Opening {WmReader& reader;bool active{true};void finish(bool ok){reader.opening=false;if(!ok)reader.close();active=false;}~Opening(){if(active)finish(false);}} opening{*holder};
                    constexpr std::uint32_t chunk=1U<<20;
                    struct Scratch {WindowsServices& self;GuestState& state;GuestMemory& memory;std::uint64_t pointer;~Scratch(){if(pointer)(void)self.free_heap(memory,pointer,state);}} cleanup{*this,gs,m,allocate_heap(m,chunk+96U)};
                    const auto scratch=cleanup.pointer;
                    if(!scratch)result=e_outofmemory;
                    else{
                        try{
                            GuestStreamAccess access{m,stream,scratch,static_cast<std::uint8_t>(x86_?32:64)};
                            const auto info=co_await access.describe();
                            if(info.status&0x80000000U)result=info.status;
                            else if(info.value>(std::uint64_t{2}<<30))result=e_outofmemory;
                            else{
                                std::vector<std::uint8_t> bytes(static_cast<std::size_t>(info.value));std::uint64_t at=0;
                                while(at<bytes.size() && !result){
                                    const auto want=static_cast<std::uint32_t>(std::min<std::uint64_t>(chunk,bytes.size()-at));
                                    const auto got=co_await access.transfer(false,at,scratch+96,want);
                                    if(got.status&0x80000000U)result=got.status;
                                    else if(!got.value)result=ns_invalid_data; // 資料流比 Stat 回報的短
                                    else{m.read(GuestAddress{scratch+96},std::span<std::uint8_t>(bytes).subspan(static_cast<std::size_t>(at),static_cast<std::size_t>(got.value)));at+=got.value;}
                                }
                                if(!result){holder->bytes=std::move(bytes);holder->size=holder->bytes.size();result=open_reader(*holder);}
                            }
                        }catch(const Failure& f){result=f.code;}
                        catch(const std::bad_alloc&){result=e_outofmemory;}
                    }
                    opening.finish(!result);
                    call.return_to(gs,result);co_return std::nullopt;
                });
            }
            if(name=="Close"){if(!r.open() || r.opening)return done(ns_invalid_request);r.close();return done(0);}
            if(name=="SetRange" || name=="SetRangeByFrame"){
                if(!r.open())return done(e_unexpected);
                std::uint64_t start=0;std::int64_t duration=0;
                if(name=="SetRange"){start=arg(1);duration=static_cast<std::int64_t>(arg(2));}
                else{
                    const auto o=r.output_for(u16(1));if(!o || !r.stream_of(r.outputs[*o]).video || !r.stream_of(r.outputs[*o]).frame_time)return done(ns_invalid_request);
                    const auto frame=arg(2);const auto count=static_cast<std::int64_t>(arg(3));const auto frame_time=r.stream_of(r.outputs[*o]).frame_time;
                    if(!frame || count<0)return done(e_invalidarg);
                    if(frame-1>static_cast<std::uint64_t>(INT64_MAX)/frame_time || (count && static_cast<std::uint64_t>(count)>static_cast<std::uint64_t>(INT64_MAX)/frame_time))return done(e_invalidarg);
                    // ASF 呈現時間只有毫秒精度：結尾留半幀容差，第 frame+count 幀不會因捨入落在範圍內。
                    start=(frame-1)*frame_time;duration=count?count*static_cast<std::int64_t>(frame_time)-static_cast<std::int64_t>(frame_time/2):0;
                }
                if(duration<0 || start>static_cast<std::uint64_t>(INT64_MAX))return done(e_invalidarg);
                try{
                    (void)mf::asf_run(mf::asf_seek_async(*r.movie,r.demux,static_cast<std::int64_t>(start),[&r](std::uint64_t at,std::span<std::uint8_t> bytes){r.read(at,bytes);return mf::AsfReadReady{};}));
                }catch(const Failure& f){return done(f.code);}
                catch(const std::invalid_argument&){return done(ns_invalid_data);}
                apply_selection(r);
                for(auto& o:r.outputs){if(o.decode)o.decode->reset(true);else o.discontinuity=true;}
                r.range_start=static_cast<std::int64_t>(start);
                r.range_end=duration && static_cast<std::uint64_t>(duration)<=static_cast<std::uint64_t>(INT64_MAX)-start?static_cast<std::int64_t>(start)+duration:INT64_MAX;
                return done(0);
            }
            if(name=="GetNextSample"){
                // (wStreamNum, ppSample, pcnsSampleTime, pcnsDuration, pdwFlags, pdwOutputNum, pwStreamNum)
                const auto number=u16(1);const auto sample_out=arg(2),time_out=arg(3),duration_out=arg(4),flags_out=arg(5),output_out=arg(6),stream_out=arg(7);
                if(!time_out)return done(e_invalidarg);
                const bool peek=!sample_out && !duration_out && !flags_out;
                if(!peek && (!sample_out || !duration_out || !flags_out))return done(e_invalidarg);
                if(!number && !output_out && !stream_out)return done(e_invalidarg);
                if(!r.open() || r.opening)return done(ns_invalid_request);
                std::optional<std::size_t> index;
                if(number){index=r.output_for(number);if(!index)return done(e_invalidarg);if(!r.outputs[*index].selection)return done(ns_invalid_request);}
                writable(sample_out,unit);writable(time_out,8);writable(duration_out,8);writable(flags_out,4);writable(output_out,4);writable(stream_out,2);
                if(sample_out)store_pointer(sample_out,0);
                try{pump(r,index);}
                catch(const Failure& f){return done(f.code);}
                catch(const std::invalid_argument&){return done(ns_invalid_data);}
                catch(const std::bad_alloc&){return done(e_outofmemory);}
                catch(const std::runtime_error&){return done(ns_invalid_data);} // 解碼器無法處理串流內容
                std::optional<std::size_t> chosen;
                if(index){if(!r.outputs[*index].decode->ready.empty())chosen=index;}
                else for(std::size_t n=0;n<r.outputs.size();++n){
                    const auto& o=r.outputs[n];if(!o.selection || o.decode->ready.empty())continue;
                    if(!chosen || o.decode->ready.front().time<r.outputs[*chosen].decode->ready.front().time)chosen=n;
                }
                if(!chosen)return done(ns_no_more_samples);
                auto& o=r.outputs[*chosen];auto& sample=o.decode->ready.front();const auto& stream=r.stream_of(o);
                store64(time_out,static_cast<std::uint64_t>(std::max<std::int64_t>(sample.time,0)));
                if(output_out)store32(output_out,*chosen);if(stream_out)store16(stream_out,stream.number);
                if(peek)return done(0);
                std::vector<std::uint8_t> bytes;
                try{bytes=stream.video && !o.compressed && !o.format.compressed?finish_frame(o.format.video,sample.bytes,stream.width,stream.height,o.format.bottom_up):sample.bytes;}
                catch(const std::runtime_error&){return done(ns_invalid_data);}
                if(bytes.size()>UINT32_MAX-16U)return done(e_outofmemory);
                const auto buffer=create({"internal-wm-buffer"},std::max<std::uint64_t>(bytes.size(),1));if(!buffer)return done(e_outofmemory);
                if(!bytes.empty())memory.write(GuestAddress{buffer+16},bytes);
                s.buffers.emplace(buffer,WmvcoreState::Buffer{1,static_cast<std::uint32_t>(bytes.size()),static_cast<std::uint32_t>(bytes.size())});
                store64(duration_out,sample.duration.value_or(0));store32(flags_out,(sample.key?1U:0U)|(sample.discontinuity?2U:0U));
                store_pointer(sample_out,buffer);o.decode->ready.pop_front();
                return done(0);
            }
            if(name=="SetStreamsSelected"){
                const auto count=u16(1);const auto numbers=arg(2),selections=arg(3);
                if(!count || !numbers || !selections)return done(e_invalidarg);if(!r.open())return done(ns_invalid_request);
                std::vector<std::pair<std::size_t,std::uint32_t>> changes;
                for(std::uint32_t n=0;n<count;++n){
                    const auto o=r.output_for(load16(numbers+n*2U));const auto value=load32(selections+n*4U);
                    if(!o)return done(ns_invalid_request);if(value>2)return done(e_invalidarg);changes.emplace_back(*o,value);
                }
                for(const auto& [o,value]:changes){
                    auto& out=r.outputs[o];
                    if(!value && out.selection && out.decode)out.decode->reset(false);
                    if(value && !out.selection)out.need_key=r.stream_of(out).video; // 重新開啟：解碼器已清除，從下一個 keyframe 起
                    out.selection=value;r.demux.select(r.stream_of(out).number,value!=0);
                }
                return done(0);
            }
            if(name=="GetStreamSelected"){
                if(!arg(2))return done(e_invalidarg);if(!r.open())return done(ns_invalid_request);
                const auto o=r.output_for(u16(1));if(!o)return done(e_invalidarg);store32(arg(2),r.outputs[*o].selection);return done(0);
            }
            if(name=="SetReadStreamSamples" || name=="GetReadStreamSamples"){
                if(!r.open())return done(e_unexpected);const auto o=r.output_for(u16(1));if(!o)return done(e_invalidarg);auto& out=r.outputs[*o];
                if(name=="GetReadStreamSamples"){if(!arg(2))return done(e_invalidarg);store32(arg(2),out.compressed?1:0);return done(0);}
                const bool compressed=u32(2)!=0;
                if(compressed!=out.compressed)retarget(r,out,out.format,compressed);
                return done(0);
            }
            if(name=="GetOutputSetting" || name=="SetOutputSetting"){
                // Get(dwOutputNum, pszName, pType, pValue, pcbLength)／Set(dwOutputNum, pszName, Type, pValue, cbLength)
                if(!arg(2))return done(e_invalidarg);if(!r.open())return done(e_unexpected);const auto o=output_index(u32(1));if(!o)return done(e_invalidarg);
                const auto key=read_text(arg(2),1024);
                const auto info=std::find_if(std::begin(output_settings),std::end(output_settings),[&](const SettingInfo& item){return item.name==key;});
                if(info==std::end(output_settings) || (!async_holder && !info->sync))return done(ns_invalid_request);
                auto& out=r.outputs[*o];auto& value=out.settings[key];const auto size=attr_size(info->type);
                if(name=="GetOutputSetting"){
                    if(!arg(3) || !arg(5))return done(e_invalidarg);
                    std::vector<std::uint8_t> current=value;
                    if(key==u"NeedsPreviousSample"){current.assign(4,0);current[0]=r.stream_of(out).video && (out.compressed || out.format.compressed);}
                    store32(arg(3),static_cast<std::uint32_t>(info->type));
                    if(!arg(4)){store16(arg(5),size);return done(0);}
                    if(load16(arg(5))<size){store16(arg(5),size);return done(asf_buffer_too_small);}
                    memory.write(GuestAddress{arg(4)},current);store16(arg(5),size);return done(0);
                }
                if(!info->writable)return done(ns_invalid_request);
                if(u32(3)!=static_cast<std::uint32_t>(info->type) || !arg(4) || u16(5)!=size)return done(e_invalidarg);
                std::vector<std::uint8_t> next(size);memory.read(GuestAddress{arg(4)},next);
                if(key==u"DynamicRangeControl" && get32(next,0)>2)return done(e_invalidarg);
                if(info->type==wm::AttrType::Bool)next={static_cast<std::uint8_t>(get32(next,0)!=0),0,0,0};
                value=std::move(next);return done(0);
            }
            if(name=="GetOutputCount"){if(!arg(1))return done(e_pointer);if(!r.open())return done(ns_invalid_request);store32(arg(1),r.outputs.size());return done(0);}
            if(name=="GetOutputProps"){
                if(!arg(2))return done(e_pointer);store_pointer(arg(2),0);if(!r.open())return done(ns_invalid_request);
                const auto o=output_index(u32(1));if(!o)return done(e_pointer);
                const auto& out=r.outputs[*o];
                return done(create_props(format_type(r,out,out.compressed?OutputFormat{true}:out.format),utf8_to_utf16(std::to_string(r.stream_of(out).number)),arg(2)));
            }
            if(name=="SetOutputProps"){
                if(!r.open())return done(ns_invalid_request);const auto o=output_index(u32(1));if(!o)return done(e_invalidarg);if(!arg(2))return done(e_pointer);
                const auto props=s.props.find(arg(2));if(props==s.props.end())return done(e_invalidarg);
                auto& out=r.outputs[*o];const auto format=output_format_for(r,out,props->second.type);
                if(!format)return done(ns_invalid_output_format);
                retarget(r,out,*format,out.compressed);return done(0);
            }
            if(name=="GetOutputFormatCount"){
                if(!arg(2))return done(e_pointer);if(!r.open())return done(e_unexpected);const auto o=output_index(u32(1));if(!o)return done(e_invalidarg);
                const auto& out=r.outputs[*o];std::uint32_t count=0;while(enumerated_format(r.stream_of(out),out.decodable,count))++count;
                store32(arg(2),count);return done(0);
            }
            if(name=="GetOutputFormat"){
                if(!arg(3))return done(e_pointer);store_pointer(arg(3),0);if(!r.open())return done(e_unexpected);
                const auto o=output_index(u32(1));if(!o)return done(e_invalidarg);const auto& out=r.outputs[*o];
                const auto format=enumerated_format(r.stream_of(out),out.decodable,u32(2));if(!format)return done(ns_invalid_output_format);
                return done(create_props(format_type(r,out,*format),utf8_to_utf16(std::to_string(r.stream_of(out).number)),arg(3)));
            }
            if(name=="GetOutputNumberForStream"){
                if(!arg(2))return done(e_pointer);if(!r.open())return done(ns_invalid_request);
                const auto o=r.output_for(u16(1));if(!o)return done(ns_invalid_request);store32(arg(2),*o);return done(0);
            }
            if(name=="GetStreamNumberForOutput"){
                if(!arg(2))return done(e_pointer);if(!r.open())return done(ns_invalid_request);
                const auto o=output_index(u32(1));if(!o)return done(ns_invalid_request);store16(arg(2),r.stream_of(r.outputs[*o]).number);return done(0);
            }
            if(name=="GetMaxOutputSampleSize"){
                if(!arg(2))return done(e_invalidarg);if(!r.open())return done(asf_invalid_state);
                const auto o=output_index(u32(1));if(!o)return done(e_invalidarg);store32(arg(2),max_output_size(r,r.outputs[*o]));return done(0);
            }
            if(name=="GetMaxStreamSampleSize"){
                if(!arg(2))return done(e_invalidarg);if(!r.open())return done(asf_invalid_state);
                const auto o=r.output_for(u16(1));if(!o)return done(e_invalidarg);
                auto copy=OutputFormat{true};const auto& out=r.outputs[*o];WmOutput probe;probe.stream=out.stream;probe.format=copy;
                store32(arg(2),max_output_size(r,probe));return done(0);
            }
            return done(e_notimpl);
        }

        if(family=="internal-wm-reader-profile"){
            if(name=="GetVersion"){if(!arg(1))return done(e_invalidarg);store32(arg(1),0x00090000U);return done(0);} // WMT_VER_9_0
            if(name=="GetName" || name=="GetDescription")return done(text_out(name=="GetName"?r.name:r.description,arg(1),arg(2),false));
            if(name=="SetName" || name=="SetDescription"){
                if(!arg(1))return done(e_invalidarg);auto text=read_text(arg(1),32767);
                // 名稱最多 256 個字元、描述最多 1024 個字元（與可編輯設定檔及設定檔 XML 的上限相同）。
                if(name=="SetName"){if(text.size()>256)return done(e_invalidarg);r.name=std::move(text);}else{if(text.size()>1024)return done(e_invalidarg);r.description=std::move(text);}
                return done(0);
            }
            if(name=="GetStreamCount"){if(!arg(1))return done(e_invalidarg);if(!r.open())return done(ns_invalid_request);store32(arg(1),r.header.streams.size());return done(0);}
            if(name=="GetStream"){
                if(!arg(2))return done(e_invalidarg);store_pointer(arg(2),0);if(!r.open())return done(ns_invalid_request);
                if(u32(1)>=r.header.streams.size())return done(e_invalidarg);return done(config_for(r,r.header.streams[u32(1)],arg(2)));
            }
            if(name=="GetStreamByNumber"){
                if(!arg(2))return done(e_invalidarg);store_pointer(arg(2),0);if(!r.open())return done(ns_invalid_request);
                const auto number=u16(1);const auto* stream=number>=1 && number<=63?r.header.find(number):nullptr;if(!stream)return done(ns_no_stream);
                return done(config_for(r,*stream,arg(2)));
            }
            if(name=="GetMutualExclusionCount"){if(!arg(1))return done(e_invalidarg);if(!r.open())return done(ns_invalid_request);store32(arg(1),r.header.exclusions.size());return done(0);}
            if(name=="GetMutualExclusion"){
                if(!arg(2))return done(e_invalidarg);store_pointer(arg(2),0);if(!r.open())return done(ns_invalid_request);
                if(u32(1)>=r.header.exclusions.size())return done(e_invalidarg);
                const auto object=create({"internal-wm-exclusion"},0);if(!object)return done(e_outofmemory);
                const auto& group=r.header.exclusions[u32(1)];WmvcoreState::Mutex x;x.type=group.type;x.streams=group.streams;s.exclusions.emplace(object,std::move(x));store_pointer(arg(2),object);return done(0);
            }
            // 結構修改（RemoveStream／AddStream／ReconfigStream／CreateNewStream／互斥群組）只有寫入器的設定檔支援。
            if(name=="CreateNewStream" && arg(2))store_pointer(arg(2),0);
            if(name=="CreateNewMutualExclusion" && arg(1))store_pointer(arg(1),0);
            return done(e_notimpl);
        }

        // IWMHeaderInfo／2／3：屬性依串流分組，索引是該串流清單中的位置。IWMHeaderInfo3 的 Ex 方法另接受 0xFFFF（整個檔案，全域索引）。
        const auto stream_valid=[&](std::uint32_t number,bool global){return (global && number==0xffff) || number==0 || (number<=127 && r.header.find(static_cast<std::uint16_t>(number)));};
        const auto attributes_of=[&](std::uint32_t number){std::vector<const wm::Attribute*> out;for(const auto& a:r.attributes)if(number==0xffff || a.stream==number)out.push_back(&a);return out;};
        // 值的兩段式輸出：count 為 16-bit（IWMHeaderInfo）或 32-bit（Ex）。
        const auto value_fits=[&](const wm::Attribute& a,std::uint64_t buffer,std::uint64_t count,bool word){
            if(!buffer)return true;return (word?load16(count):load32(count))>=a.value.size();};
        if(name=="GetAttributeCount" || name=="GetAttributeCountEx"){
            const bool ex=name=="GetAttributeCountEx";
            if(!arg(2))return done(ex?e_pointer:e_invalidarg);if(!r.open())return done(ns_invalid_request);if(!stream_valid(u16(1),ex))return done(ex?ns_invalid_request:e_invalidarg);
            store16(arg(2),std::min<std::size_t>(attributes_of(u16(1)).size(),0xffff));return done(0);
        }
        if(name=="GetAttributeByIndex"){
            // (wIndex, pwStreamNum, pwszName, pcchNameLen, pType, pValue, pcbLength)
            const auto index=u16(1);const auto stream_pointer=arg(2),name_out=arg(3),name_count=arg(4),type_out=arg(5),value_out=arg(6),value_count=arg(7);
            if(!stream_pointer || !name_count || !type_out || !value_count)return done(e_invalidarg);if(!r.open())return done(ns_invalid_request);
            const auto number=load16(stream_pointer);if(!stream_valid(number,false))return done(e_invalidarg);
            const auto list=attributes_of(number);if(index>=list.size())return done(asf_not_found);const auto& a=*list[index];
            if(a.value.size()>0xffffU || a.name.size()+1>0xffffU)return done(e_unexpected);
            const bool name_fits=!name_out || load16(name_count)>=a.name.size()+1;
            store32(type_out,static_cast<std::uint32_t>(a.type));
            if(!name_fits || !value_fits(a,value_out,value_count,true)){store16(name_count,a.name.size()+1);store16(value_count,a.value.size());return done(asf_buffer_too_small);}
            if(name_out)write_text(name_out,a.name);if(value_out && !a.value.empty())memory.write(GuestAddress{value_out},a.value);
            store16(name_count,a.name.size()+1);store16(value_count,a.value.size());return done(0);
        }
        if(name=="GetAttributeByName"){
            // (pwStreamNum, pszName, pType, pValue, pcbLength)
            const auto stream_pointer=arg(1),key_pointer=arg(2),type_out=arg(3),value_out=arg(4),value_count=arg(5);
            if(!stream_pointer || !key_pointer || !type_out || !value_count)return done(e_invalidarg);if(!r.open())return done(ns_invalid_request);
            const auto number=load16(stream_pointer);if(!stream_valid(number,false))return done(e_invalidarg);
            const auto key=read_text(key_pointer,1025);if(key.empty() || key.size()>1024)return done(e_invalidarg);
            const auto list=attributes_of(number);const auto match=std::find_if(list.begin(),list.end(),[&](const wm::Attribute* a){return a->name==key;});
            if(match==list.end())return done(asf_not_found);const auto& a=**match;if(a.value.size()>0xffffU)return done(e_unexpected);
            store32(type_out,static_cast<std::uint32_t>(a.type));
            if(!value_fits(a,value_out,value_count,true)){store16(value_count,a.value.size());return done(asf_buffer_too_small);}
            if(value_out && !a.value.empty())memory.write(GuestAddress{value_out},a.value);store16(value_count,a.value.size());return done(0);
        }
        if(name=="GetMarkerCount" || name=="GetScriptCount"){
            if(!arg(1))return done(e_invalidarg);if(!r.open())return done(ns_invalid_request);
            store16(arg(1),std::min<std::size_t>(name=="GetMarkerCount"?r.header.markers.size():r.header.scripts.size(),0xffff));return done(0);
        }
        if(name=="GetMarker"){
            // (wIndex, pwszMarkerName, pcchMarkerNameLen, pcnsMarkerTime)
            // 查名稱長度的第一段呼叫依官方文件傳 NULL 的 pwszMarkerName 與 pcnsMarkerTime。
            if(!arg(3))return done(e_invalidarg);if(!r.open())return done(ns_invalid_request);
            if(u16(1)>=r.header.markers.size())return done(e_invalidarg);const auto& marker=r.header.markers[u16(1)];
            const auto status=text_out(marker.name,arg(2),arg(3),true);if(status)return done(status);if(arg(4))store64(arg(4),marker.time);return done(0);
        }
        if(name=="GetScript"){
            // (wIndex, pwszType, pcchTypeLen, pwszCommand, pcchCommandLen, pcnsScriptTime)
            if(!arg(3) || !arg(5) || !arg(6))return done(e_invalidarg);if(!r.open())return done(ns_invalid_request);
            if(u16(1)>=r.header.scripts.size())return done(e_invalidarg);const auto& script=r.header.scripts[u16(1)];
            if(script.type.size()+1>0xffffU || script.command.size()+1>0xffffU)return done(e_unexpected);
            const bool type_fits=!arg(2) || load16(arg(3))>=script.type.size()+1,command_fits=!arg(4) || load16(arg(5))>=script.command.size()+1;
            store16(arg(3),script.type.size()+1);store16(arg(5),script.command.size()+1);
            if(!type_fits || !command_fits)return done(asf_buffer_too_small);
            if(arg(2))write_text(arg(2),script.type);if(arg(4))write_text(arg(4),script.command);store64(arg(6),script.time);return done(0);
        }
        if(name=="GetCodecInfoCount"){if(!arg(1))return done(e_invalidarg);if(!r.open())return done(ns_invalid_request);store32(arg(1),r.header.codecs.size());return done(0);}
        if(name=="GetCodecInfo"){
            // (wIndex, pcchName, pwszName, pcchDescription, pwszDescription, pCodecType, pcbCodecInfo, pbCodecInfo)
            if(!arg(2) || !arg(4) || !arg(6) || !arg(7))return done(e_invalidarg);if(!r.open())return done(ns_invalid_request);
            if(u32(1)>=r.header.codecs.size())return done(e_invalidarg);const auto& codec=r.header.codecs[u32(1)];
            if(codec.name.size()+1>0xffffU || codec.description.size()+1>0xffffU || codec.info.size()>0xffffU)return done(e_unexpected);
            const bool fits=(!arg(3) || load16(arg(2))>=codec.name.size()+1) && (!arg(5) || load16(arg(4))>=codec.description.size()+1) && (!arg(8) || load16(arg(7))>=codec.info.size());
            store16(arg(2),codec.name.size()+1);store16(arg(4),codec.description.size()+1);store16(arg(7),codec.info.size());store32(arg(6),codec.type);
            if(!fits)return done(asf_buffer_too_small);
            if(arg(3))write_text(arg(3),codec.name);if(arg(5))write_text(arg(5),codec.description);if(arg(8) && !codec.info.empty())memory.write(GuestAddress{arg(8)},codec.info);
            return done(0);
        }
        if(name=="GetAttributeIndices"){
            // (wStreamNum, pwszName（NULL 為全部）, pwLangIndex（NULL 為所有語言）, pwIndices, pwCount)
            if(!arg(5))return done(e_pointer);if(!r.open())return done(ns_invalid_request);if(!stream_valid(u16(1),true))return done(ns_invalid_request);
            std::optional<std::u16string> key;if(arg(2))key=read_text(arg(2),1025);if(key && key->size()>1024)return done(ns_invalid_request); // 名稱上限 1024 字元
            std::optional<std::uint16_t> language;if(arg(3))language=load16(arg(3));
            if(language && *language>=std::max<std::size_t>(1,r.header.languages.size()))return done(ns_invalid_request); // 索引 0 一律有效
            const auto list=attributes_of(u16(1));std::vector<std::uint16_t> matches;
            for(std::size_t n=0;n<list.size() && n<0xffff;++n)if((!key || list[n]->name==*key) && (!language || list[n]->language==*language))matches.push_back(static_cast<std::uint16_t>(n));
            std::reverse(matches.begin(),matches.end()); // 官方文件：索引依遞減順序，方便由後往前刪除
            if(!arg(4)){store16(arg(5),matches.size());return done(0);}
            if(load16(arg(5))<matches.size()){store16(arg(5),matches.size());return done(ns_sdk_buffer_too_small);}
            for(std::size_t n=0;n<matches.size();++n)store16(arg(4)+n*2,matches[n]);store16(arg(5),matches.size());return done(0);
        }
        if(name=="GetAttributeByIndexEx"){
            // (wStreamNum, wIndex, pwszName, pwNameLen, pType, pwLangIndex, pValue, pdwDataLength)
            if(!arg(4) || !arg(5) || !arg(8))return done(e_pointer);if(!r.open())return done(ns_invalid_request);if(!stream_valid(u16(1),true))return done(ns_invalid_request);
            const auto list=attributes_of(u16(1));if(u16(2)>=list.size())return done(ns_invalid_request);const auto& a=*list[u16(2)];
            if(a.name.size()+1>0xffffU)return done(e_unexpected);
            const bool name_fits=!arg(3) || load16(arg(4))>=a.name.size()+1;
            store32(arg(5),static_cast<std::uint32_t>(a.type));if(arg(6))store16(arg(6),a.language);
            if(!name_fits || !value_fits(a,arg(7),arg(8),false)){store16(arg(4),a.name.size()+1);store32(arg(8),a.value.size());return done(ns_sdk_buffer_too_small);}
            if(arg(3))write_text(arg(3),a.name);if(arg(7) && !a.value.empty())memory.write(GuestAddress{arg(7)},a.value);
            store16(arg(4),a.name.size()+1);store32(arg(8),a.value.size());return done(0);
        }
        if(r.editor){
            // 中繼資料編輯器：屬性、標記、腳本與編解碼器清單的修改先存在記憶體，Flush 時寫回檔案。衍生屬性（列在最前面）唯讀。
            const bool mutating=name=="SetAttribute" || name=="AddAttribute" || name=="ModifyAttribute" || name=="DeleteAttribute" || name=="AddMarker" ||
                name=="RemoveMarker" || name=="AddScript" || name=="RemoveScript" || name=="AddCodecInfo";
            // 寫入器不支援標記（官方文件：寫入器的 AddMarker 回 E_NOTIMPL、RemoveMarker 不支援）；腳本在 BeginWriting 之前可以加入。
            if(r.writer && (name=="AddMarker" || name=="RemoveMarker"))return done(e_notimpl);
            if(mutating && !r.editing)return done(asf_invalid_state);
            if(mutating && r.locked)return done(ns_invalid_request); // 寫入器：BeginWriting 之後標頭已送出
            const auto special_name=[&](std::uint32_t stream,std::u16string_view key){
                if(r.writer)return !stream && wm::derived_name(key);
                return !stream && std::any_of(r.attributes.begin(),r.attributes.begin()+static_cast<std::ptrdiff_t>(r.derived),[&](const wm::Attribute& a){return a.name==key;});};
            const auto language_ok=[&](std::uint32_t index){return index<std::max<std::size_t>(1,r.header.languages.size());};
            // 指定串流清單（0xFFFF 為全域）中第 index 個屬性在 r.attributes 的位置。
            const auto locate=[&](std::uint32_t stream,std::uint32_t index)->std::optional<std::size_t>{
                const auto list=attributes_of(stream);if(index>=list.size())return std::nullopt;return static_cast<std::size_t>(list[index]-r.attributes.data());};
            // 客體提供的值（API 表示）→ 屬性：固定長度型別的長度必須相符，字串取到第一個 0 為止，BOOL 正規化為 0／1。
            const auto read_value=[&](std::uint32_t type,std::uint64_t pointer,std::uint64_t length,wm::Attribute& out)->std::uint32_t{
                constexpr std::array<std::size_t,7> fixed{4,0,0,4,8,2,16}; // DWORD、STRING、BINARY、BOOL、QWORD、WORD、GUID
                if(type>6)return e_invalidarg;if(length && !pointer)return e_pointer;
                if(fixed[type] && length<fixed[type])return ns_sdk_buffer_too_small;if(fixed[type] && length!=fixed[type])return e_invalidarg;
                if(length>(16U<<20))return e_invalidarg;
                std::vector<std::uint8_t> bytes(static_cast<std::size_t>(length));if(length)memory.read(GuestAddress{pointer},bytes);
                out.type=static_cast<wm::AttrType>(type);
                if(out.type==wm::AttrType::String){if(length%2)return e_invalidarg;out.value=wm::header_detail::string_value(wm::header_detail::text(bytes,0,bytes.size()));}
                else if(out.type==wm::AttrType::Bool){const bool set=std::any_of(bytes.begin(),bytes.end(),[](std::uint8_t b){return b!=0;});out.value={static_cast<std::uint8_t>(set),0,0,0};}
                else out.value=std::move(bytes);
                return 0;};
            const auto read_name=[&](std::uint64_t pointer)->std::optional<std::u16string>{auto key=read_text(pointer,1025);if(key.empty() || key.size()>1024)return std::nullopt;return key;};
            if(name=="SetAttribute"){
                // (wStreamNum, pszName, Type, pValue, WORD cbLength)：取代同串流、語言 0 的第一個同名屬性並移除其餘同名者，沒有時新增；不支援 GUID 型別。
                if(!stream_valid(u16(1),false) || !arg(2))return done(e_invalidarg);
                const auto key=read_name(arg(2));if(!key || u32(3)==static_cast<std::uint32_t>(wm::AttrType::Guid))return done(e_invalidarg);
                if(special_name(u16(1),*key))return done(ns_attribute_read_only);
                wm::Attribute item{u16(1),0,*key,{},{}};if(const auto status=read_value(u32(3),arg(4),u16(5),item))return done(status);
                const auto same=[stream=item.stream,key=item.name](const wm::Attribute& a){return a.stream==stream && !a.language && a.name==key;};
                const auto first=std::find_if(r.attributes.begin()+static_cast<std::ptrdiff_t>(r.derived),r.attributes.end(),same);
                if(first==r.attributes.end()){
                    if(attributes_of(u16(1)).size()>=0xffff)return done(e_invalidarg);
                    r.attributes.push_back(std::move(item));
                }else{
                    const auto at=first-r.attributes.begin();r.attributes[static_cast<std::size_t>(at)]=std::move(item);
                    r.attributes.erase(std::remove_if(r.attributes.begin()+at+1,r.attributes.end(),same),r.attributes.end());
                }
                r.changes.attributes=true;return done(0);
            }
            if(name=="AddAttribute"){
                // (wStreamNum, pszName, pwIndex, Type, wLangIndex, pValue, dwLength)：同名屬性可以重複；pwIndex（可為 NULL）取得新屬性在該串流清單的索引。
                if(!stream_valid(u16(1),false))return done(ns_invalid_request);if(!arg(2))return done(e_pointer);
                const auto key=read_name(arg(2));if(!key || !language_ok(u16(5)))return done(e_invalidarg);
                if(special_name(u16(1),*key))return done(ns_attribute_read_only);
                if(attributes_of(u16(1)).size()>=0xffff)return done(e_invalidarg);
                wm::Attribute item{u16(1),u16(5),*key,{},{}};if(const auto status=read_value(u32(4),arg(6),u32(7),item))return done(status);
                r.attributes.push_back(std::move(item));r.changes.attributes=true;
                if(arg(3))store16(arg(3),attributes_of(u16(1)).size()-1);
                return done(0);
            }
            if(name=="ModifyAttribute"){
                // (wStreamNum（0xFFFF＝全域索引）, wIndex, Type, wLangIndex, pValue, dwLength)：名稱與串流不變。
                if(!stream_valid(u16(1),true))return done(ns_invalid_request);const auto at=locate(u16(1),u16(2));if(!at)return done(ns_invalid_request);
                if(*at<r.derived)return done(ns_attribute_read_only);if(!language_ok(u16(4)))return done(e_invalidarg);
                auto item=r.attributes[*at];item.language=u16(4);if(const auto status=read_value(u32(3),arg(5),u32(6),item))return done(status);
                r.attributes[*at]=std::move(item);r.changes.attributes=true;return done(0);
            }
            if(name=="DeleteAttribute"){
                // (wStreamNum（0xFFFF＝全域索引）, wIndex)：之後的索引往前移，刪除多個時應依 GetAttributeIndices 的遞減順序。
                if(!stream_valid(u16(1),true))return done(ns_invalid_request);const auto at=locate(u16(1),u16(2));if(!at)return done(ns_invalid_request);
                if(*at<r.derived)return done(ns_attribute_read_only);
                r.attributes.erase(r.attributes.begin()+static_cast<std::ptrdiff_t>(*at));r.changes.attributes=true;return done(0);
            }
            if(name=="AddMarker"){
                // (pwszMarkerName（最多 5120 字元）, cnsMarkerTime)：依時間排序插入（同時間排在既有標記之後）。
                if(!arg(1))return done(e_pointer);auto key=read_text(arg(1),5121);if(key.size()>5120)return done(e_invalidarg);
                const auto time=arg(2);if(time>UINT64_MAX-r.header.preroll_time() || r.header.markers.size()>=0xffff)return done(e_invalidarg);
                const auto at=std::upper_bound(r.header.markers.begin(),r.header.markers.end(),time,[](std::uint64_t t,const wm::Marker& m){return t<m.time;});
                r.header.markers.insert(at,wm::Marker{std::move(key),time});r.changes.markers=true;return done(0);
            }
            if(name=="RemoveMarker"){
                if(u16(1)>=r.header.markers.size())return done(asf_not_found);
                r.header.markers.erase(r.header.markers.begin()+u16(1));r.changes.markers=true;return done(0);
            }
            if(name=="AddScript"){
                // (pwszType（最多 1024 字元）, pwszCommand（最多 10240 字元）, cnsScriptTime)：容器以含 Preroll 的毫秒（DWORD）保存，依時間排序插入。
                if(!arg(1) || !arg(2))return done(e_pointer);
                auto type=read_text(arg(1),1025);auto command=read_text(arg(2),10241);
                if(type.empty() || command.empty() || type.size()>1024 || command.size()>10240)return done(e_invalidarg);
                const auto time=arg(3);const auto preroll=r.header.preroll_time();
                if(time>UINT64_MAX-preroll || (time+preroll)/10000U>UINT32_MAX || r.header.scripts.size()>=0xffff)return done(e_invalidarg);
                const auto at=std::upper_bound(r.header.scripts.begin(),r.header.scripts.end(),time,[](std::uint64_t t,const wm::Script& c){return t<c.time;});
                r.header.scripts.insert(at,wm::Script{std::move(type),std::move(command),time});r.changes.scripts=true;return done(0);
            }
            if(name=="RemoveScript"){
                if(u16(1)>=r.header.scripts.size())return done(asf_not_found);
                r.header.scripts.erase(r.header.scripts.begin()+u16(1));r.changes.scripts=true;return done(0);
            }
            if(name=="AddCodecInfo"){
                // (pwszName, pwszDescription, WMT_CODEC_INFO_TYPE codecType, WORD cbCodecInfo, pbCodecInfo)：NULL 字串視為空字串。
                const auto type=u32(3);if(type!=0 && type!=1 && type!=0xffffffffU)return done(e_invalidarg);
                const auto size=u16(4);if(size && !arg(5))return done(e_pointer);
                auto codec_name=arg(1)?read_text(arg(1),0xffff):std::u16string{};auto description=arg(2)?read_text(arg(2),0xffff):std::u16string{};
                if(codec_name.size()>0xfffe || description.size()>0xfffe || r.header.codecs.size()>=0xffff)return done(e_invalidarg);
                wm::Codec codec{type,std::move(codec_name),std::move(description),std::vector<std::uint8_t>(size)};if(size)memory.read(GuestAddress{arg(5)},codec.info);
                r.header.codecs.push_back(std::move(codec));r.changes.codecs=true;return done(0);
            }
        }
        // 讀取器：SetAttribute／AddMarker／RemoveMarker／AddScript／RemoveScript／ModifyAttribute／AddAttribute／DeleteAttribute／AddCodecInfo
        // 依官方文件只有寫入器與中繼資料編輯器支援，讀取器不改寫檔案。
        return done(e_notimpl);
    }

    if(family=="internal-wm-async-delivery" && name=="Run"){
        // 非同步讀取器的遞送執行緒（CreateThread 的進入點，參數為啟動代號）：依序送出通知，再依時間戳交付樣本；物件最終 Release 後結束。
        std::shared_ptr<WmReader> reader;std::shared_ptr<WmAsync> async;std::uint64_t buffer_table=0;
        if(!service_callback::completed(this,threads_.current,service.symbol,state)){
            const auto found=s.starting.find(arg(0));if(found==s.starting.end())return done(0);
            reader=found->second.first;async=found->second.second;s.starting.erase(found);
            buffer_table=vtable("internal-wm-buffer");
        }
        return nested_continuation(state,memory,service.symbol,[this,service,reader,async,buffer_table](GuestState& gs,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(gs,m,service);auto& r=*reader;auto& a=*async;
            const unsigned width=x86_?4U:8U;const auto pointer_bits=static_cast<std::uint8_t>(width*8);
            const auto method=[&m,width,pointer_bits](std::uint64_t object,unsigned slot){return m.load(GuestAddress{m.load(GuestAddress{object},pointer_bits)+slot*width},pointer_bits);};
            const auto entry=[this](std::string_view dll,std::string_view target){const auto stub=host_service_stub(dll,target);return stub.value?stub.value:resolve(dll,target).value;};
            // QWORD 參數：x86 拆成低、高兩個堆疊槽。
            const auto quad=[this](std::vector<std::uint64_t>& out,std::uint64_t value){if(x86_){out.push_back(value&UINT32_MAX);out.push_back(value>>32);}else out.push_back(value);};
            const auto post=[&a](std::uint32_t status,std::uint32_t hr,std::uint32_t type,std::vector<std::uint8_t> value){
                a.notices.push_back(WmNotice{false,status,hr,type,std::move(value),0,false,false,a.callback,a.advanced,a.context});};
            const auto post_time=[&a](std::int64_t time){a.notices.push_back(WmNotice{true,0,0,0,{},static_cast<std::uint64_t>(std::max<std::int64_t>(time,0)),false,false,a.callback,a.advanced,a.start_context});};
            const auto release_host_buffer=[this,&m,&gs](std::uint64_t buffer){
                auto& st=*wmvcore_;const auto found=st.buffers.find(buffer);if(found!=st.buffers.end() && !--found->second.references){st.buffers.erase(found);(void)free_heap(m,buffer,gs);}};
            // 停止遞送（結尾或錯誤）：保留目前位置，之後可用 WM_START_CURRENTPOSITION 繼續。
            const auto halt=[this,&a]{a.media_base=media_position(a,runtime_.clock_ticks);a.running=false;};
            // 取消（執行緒在回呼中結束、TerminateThread）時由解構子釋放 scratch 並標記遞送執行緒已結束：下一次 Open 建立新的遞送
            // 執行緒並沿用喚醒事件與尚未處理的通知。正常結束時 finish 先執行並解除，避免框架稍後銷毀時覆寫新執行緒的狀態。
            struct Life {WindowsServices& self;GuestState& state;GuestMemory& memory;WmAsync& async;std::uint64_t scratch;bool active{true};
                void finish(){if(scratch)(void)self.free_heap(memory,scratch,state);scratch=0;if(active)async.thread=false;active=false;}~Life(){finish();}} life{*this,gs,m,a,allocate_heap(m,64)};
            const auto scratch=life.scratch;
            while(true){
                if(!a.notices.empty()){
                    const auto notice=std::move(a.notices.front());a.notices.pop_front();
                    if(!notice.silent){
                        if(notice.time){
                            if(notice.advanced){std::vector<std::uint64_t> args{notice.advanced};quad(args,notice.at);args.push_back(notice.context);(void)co_await service_callback::call(method(notice.advanced,4),std::move(args));}
                        }else if(notice.callback){
                            std::uint64_t value=0;if(!notice.value.empty() && notice.value.size()<=48 && scratch){m.write(GuestAddress{scratch+16},notice.value);value=scratch+16;}
                            (void)co_await service_callback::call(method(notice.callback,3),{notice.callback,notice.status,notice.hr,notice.type,value,notice.context});
                        }
                    }
                    if(notice.release){
                        if(notice.advanced)(void)co_await service_callback::call(method(notice.advanced,2),{notice.advanced});
                        if(notice.callback)(void)co_await service_callback::call(method(notice.callback,2),{notice.callback});
                    }
                    continue;
                }
                if(a.released)break;
                if(!r.open() || r.opening || !a.running || a.paused || !a.callback){(void)co_await service_callback::call(entry("kernel32.dll","WaitForSingleObjectEx"),{a.event,UINT32_MAX,0});continue;}
                const auto generation=a.generation;std::uint32_t error=0;
                try{for(std::size_t n=0;n<r.outputs.size();++n)if(r.outputs[n].selection)pump(r,n);}
                catch(const Failure& f){error=f.code;}
                catch(const std::bad_alloc&){error=e_outofmemory;}
                catch(const std::exception&){error=ns_invalid_data;} // 檔案截斷、解碼器無法處理串流內容
                if(error){halt();post(0,error,0,{});continue;} // WMT_ERROR
                std::optional<std::size_t> chosen;
                for(std::size_t n=0;n<r.outputs.size();++n){
                    const auto& o=r.outputs[n];if(!o.selection || !o.decode || o.decode->ready.empty())continue;
                    if(!chosen || o.decode->ready.front().time<r.outputs[*chosen].decode->ready.front().time)chosen=n;
                }
                if(!chosen){
                    // 所有已選取的輸出都結束：段落因 Start 指定的長度而結束時為 WMT_END_OF_SEGMENT（pValue 為長度），否則 WMT_EOF。目前位置
                    // 停在段落或內容結尾（不以時鐘推算），之後以 WM_START_CURRENTPOSITION 從這裡接續。Broadcast 檔案（Play Duration 無效）或
                    // Play Duration 比已交付內容短時，內容長度至少是已交付樣本的最晚結束時間。
                    halt();
                    const auto valid=std::max(media_length(r),a.delivered_end);
                    a.media_base=std::max<std::int64_t>(std::min(r.range_end,valid),0);
                    if(a.user_clock && a.time_pending && a.target){a.time_pending=false;post_time(*a.target);}
                    if(a.segment && r.range_hit){
                        std::vector<std::uint8_t> value(8);for(unsigned n=0;n<8;++n)value[n]=static_cast<std::uint8_t>(a.duration>>(n*8));
                        post(5,0,static_cast<std::uint32_t>(wm::AttrType::Qword),std::move(value));
                    }else post(4,0,0,{});
                    continue;
                }
                auto& o=r.outputs[*chosen];const auto& stream=r.stream_of(o);
                std::int64_t early=0;
                if(const auto setting=o.settings.find(std::u16string_view(u"EarlyDataDelivery"));setting!=o.settings.end())early=static_cast<std::int64_t>(std::min<std::uint32_t>(get32(setting->second,0),3600000U))*10000;
                const auto& front=o.decode->ready.front();const auto due=front.time-early;
                if(a.user_clock){
                    const auto limit=a.target.value_or(INT64_MIN);
                    if(due>limit){
                        if(a.time_pending){a.time_pending=false;a.media_base=std::max(a.media_base,std::min(limit,std::max(media_length(r),a.delivered_end)));post_time(limit);continue;}
                        (void)co_await service_callback::call(entry("kernel32.dll","WaitForSingleObjectEx"),{a.event,UINT32_MAX,0});continue;
                    }
                }else{
                    const auto now=media_position(a,runtime_.clock_ticks);
                    if(due>now){
                        const auto ticks=(static_cast<double>(due)-static_cast<double>(now))/static_cast<double>(a.rate);
                        const auto ms=static_cast<std::uint32_t>(std::clamp(std::ceil(ticks/10000.0),1.0,1000.0));
                        (void)co_await service_callback::call(entry("kernel32.dll","WaitForSingleObjectEx"),{a.event,ms,0});continue;
                    }
                    // NotifyLateDelivery 之後：略過已經遲到的非關鍵視訊樣本，直到下一個關鍵畫面。
                    if(a.lateness && stream.video && !front.key && front.time<now){o.decode->ready.pop_front();a.dataloss.insert(*chosen);continue;}
                }
                auto taken=std::move(o.decode->ready.front());o.decode->ready.pop_front();
                if(taken.key)a.lateness=0;
                if(a.user_clock)a.media_base=std::max(a.media_base,taken.time); // 應用程式提供時鐘：目前位置為已交付的最新樣本時間
                {const auto span=static_cast<std::int64_t>(std::min<std::uint64_t>(taken.duration.value_or(0),static_cast<std::uint64_t>(INT64_MAX)));
                 a.delivered_end=std::max(a.delivered_end,taken.time>INT64_MAX-span?INT64_MAX:taken.time+span);}
                const bool to_stream=o.compressed,raw=o.compressed || o.format.compressed;
                const auto output=static_cast<std::uint32_t>(*chosen);const auto number=stream.number;
                std::vector<std::uint8_t> bytes;
                try{bytes=stream.video && !raw?finish_frame(o.format.video,std::move(taken.bytes),stream.width,stream.height,o.format.bottom_up):std::move(taken.bytes);}
                catch(const std::bad_alloc&){error=e_outofmemory;}
                catch(const std::exception&){error=ns_invalid_data;}
                if(!error && bytes.size()>UINT32_MAX-16U)error=e_outofmemory;
                if(error){halt();post(0,error,0,{});continue;}
                const auto flags=(taken.key?1U:0U)|(taken.discontinuity?2U:0U)|(a.dataloss.erase(*chosen)?4U:0U); // WM_SF_CLEANPOINT、DISCONTINUITY、DATALOSS
                const auto time=static_cast<std::uint64_t>(std::max<std::int64_t>(taken.time,0)),duration=taken.duration.value_or(0);
                const auto callback=a.callback,advanced=a.advanced,context=a.start_context;
                if(to_stream && !advanced)continue;
                const bool allocate=advanced && (to_stream?a.allocate_streams.contains(number):a.allocate_outputs.contains(output));
                std::uint64_t buffer=0;
                if(allocate){
                    // 應用程式配置：AllocateForStream／AllocateForOutput 取得 INSSBuffer，檢查 GetMaxLength 後寫入 GetBuffer 並 SetLength。
                    if(!scratch){a.dataloss.insert(*chosen);continue;}
                    m.store(GuestAddress{scratch},pointer_bits,0);
                    const auto hr=static_cast<std::uint32_t>(co_await service_callback::call(method(advanced,to_stream?7U:8U),{advanced,to_stream?std::uint64_t{number}:std::uint64_t{output},static_cast<std::uint32_t>(bytes.size()),scratch,context}));
                    buffer=m.load(GuestAddress{scratch},pointer_bits);
                    bool usable=!(hr&0x80000000U) && buffer;std::uint64_t data=0;
                    if(usable){m.store(GuestAddress{scratch+8},32,0);usable=!(static_cast<std::uint32_t>(co_await service_callback::call(method(buffer,5),{buffer,scratch+8}))&0x80000000U) && m.load(GuestAddress{scratch+8},32)>=bytes.size();}
                    if(usable){m.store(GuestAddress{scratch+16},pointer_bits,0);usable=!(static_cast<std::uint32_t>(co_await service_callback::call(method(buffer,6),{buffer,scratch+16}))&0x80000000U);data=m.load(GuestAddress{scratch+16},pointer_bits);usable=usable && data;}
                    if(usable){if(!bytes.empty())m.write(GuestAddress{data},bytes);(void)co_await service_callback::call(method(buffer,4),{buffer,static_cast<std::uint32_t>(bytes.size())});}
                    if(!usable){if(buffer)(void)co_await service_callback::call(method(buffer,2),{buffer});if(a.generation==generation)a.dataloss.insert(*chosen);continue;}
                }else{
                    if(!buffer_table){a.dataloss.insert(*chosen);continue;}
                    buffer=allocate_heap(m,16U+std::max<std::uint64_t>(bytes.size(),1));
                    if(!buffer){halt();post(0,e_outofmemory,0,{});continue;}
                    m.store(GuestAddress{buffer},pointer_bits,buffer_table);if(!bytes.empty())m.write(GuestAddress{buffer+16},bytes);
                    wmvcore_->buffers.emplace(buffer,WmvcoreState::Buffer{1,static_cast<std::uint32_t>(bytes.size()),static_cast<std::uint32_t>(bytes.size())});
                }
                // Stop／Close／重新定位的 Start 期間取得的樣本不交付（只改速率的 Start 不影響）；回呼返回後讀取器釋放樣本（應用程式要保留須自行 AddRef）。
                if(a.generation==generation && !a.released){
                    const auto target=to_stream?advanced:callback;
                    std::vector<std::uint64_t> args{target,to_stream?std::uint64_t{number}:std::uint64_t{output}};quad(args,time);quad(args,duration);
                    args.push_back(flags);args.push_back(buffer);args.push_back(context);
                    (void)co_await service_callback::call(method(target,to_stream?3U:4U),std::move(args));
                }
                if(allocate)(void)co_await service_callback::call(method(buffer,2),{buffer});else release_host_buffer(buffer);
            }
            if(a.event){const auto event=a.event;a.event=0;(void)co_await service_callback::call(entry("kernel32.dll","CloseHandle"),{event});}
            life.finish();call.return_to(gs,0);co_return std::nullopt;
        });
    }

    if(family=="internal-wm-output-props" || family=="internal-wm-input-props"){
        // IWMOutputMediaProps（讀取器）與 IWMInputMediaProps（寫入器）共用狀態；物件種類必須與方法表相符。
        const auto found=s.props.find(arg(0));
        if(found==s.props.end() || found->second.input!=(family=="internal-wm-input-props"))return done(name=="AddRef" || name=="Release"?0U:e_unexpected);
        auto& p=found->second;
        if(name=="QueryInterface")return done(query({{{iid_unknown,iid_media_props,p.input?iid_input_media_props:iid_output_media_props},arg(0)}},p.references));
        if(name=="AddRef")return done(++p.references);
        if(name=="Release"){if(--p.references)return done(p.references);const auto object=found->first;s.props.erase(found);(void)free_heap(memory,object,state);return done(0);}
        if(name=="GetType"){if(!arg(1))return done(e_pointer);write_id(arg(1),p.type.major);return done(0);}
        if(name=="GetMediaType")return done(media_type_out(p.type,arg(1),arg(2)));
        if(name=="SetMediaType"){if(!arg(1))return done(e_pointer);auto type=read_media_type(arg(1));if(!type)return done(e_invalidarg);p.type=std::move(*type);return done(0);}
        if(name=="GetStreamGroupName" || name=="GetGroupName")return done(text_out(u"",arg(1),arg(2),true));
        if(name=="GetConnectionName")return done(text_out(p.connection,arg(1),arg(2),true));
        return done(e_notimpl);
    }

    if(family=="internal-wm-buffer"){
        const auto found=s.buffers.find(arg(0));if(found==s.buffers.end())return done(name=="AddRef" || name=="Release"?0U:e_unexpected);
        auto& b=found->second;
        if(name=="QueryInterface")return done(query({{{iid_unknown,iid_buffer},arg(0)}},b.references));
        if(name=="AddRef")return done(++b.references);
        if(name=="Release"){if(--b.references)return done(b.references);const auto object=found->first;s.buffers.erase(found);(void)free_heap(memory,object,state);return done(0);}
        if(name=="GetLength" || name=="GetMaxLength"){if(!arg(1))return done(e_invalidarg);store32(arg(1),name=="GetLength"?b.length:b.maximum);return done(0);}
        if(name=="SetLength"){if(u32(1)>b.maximum)return done(e_invalidarg);b.length=u32(1);return done(0);}
        if(name=="GetBuffer"){if(!arg(1))return done(e_invalidarg);store_pointer(arg(1),arg(0)+16);return done(0);}
        if(name=="GetBufferAndLength"){if(!arg(1) || !arg(2))return done(e_invalidarg);store_pointer(arg(1),arg(0)+16);store32(arg(2),b.length);return done(0);}
        return done(e_notimpl);
    }

#include "wm_profile_services.inc"
#include "wm_backup_services.inc"
#include "wm_writer_services.inc"
    return done(e_notimpl);
}
}
