#pragma once
#include <random>
#include "wm_profile.hpp"
#include "wm_asf_mux.hpp"
#include <optional>
#include <span>
#include <vector>
// ASF 串流格式與 WM_MEDIA_TYPE 的互轉：wmvcore（IWMProfile／IWMWriter／IWMReader）與 Media Foundation 的 ASF 設定檔、
// 多工器、接收端共用，不各自實作。只處理資料，不含客體 ABI。
namespace x64arm::wm::stream_media {
using mf::asf_detail::id;
// 寫入端的預設封包大小（WMCreateWriter 與 MF ASF 設定檔沒有指定 MF_ASFPROFILE_MAXPACKETSIZE 時）。
inline constexpr std::uint32_t default_packet_size=3200;
// 新檔案的 File ID（第 4 版 GUID）：WM 寫入器與 MF ASF 內容資訊共用。
inline Id random_file_id(){
    std::random_device device;Id out{};for(unsigned i=0;i<16;i+=4){const auto v=device();for(unsigned b=0;b<4;++b)out[i+b]=static_cast<std::uint8_t>(v>>(8*b));}
    out[7]=static_cast<std::uint8_t>((out[7]&0x0f)|0x40);out[8]=static_cast<std::uint8_t>((out[8]&0x3f)|0x80);return out;
}
inline constexpr Id fourcc_guid(std::uint32_t code){return id(code,0,0x10,{0x80,0x00,0x00,0xaa,0x00,0x38,0x9b,0x71});}
inline constexpr Id media_video=fourcc_guid(0x73646976),media_audio=fourcc_guid(0x73647561),media_script=fourcc_guid(0x73636d64);
inline constexpr Id media_image=id(0x34a50fd8,0x8aa5,0x4386,{0x81,0xfe,0xa0,0xef,0xe0,0x48,0x8e,0x31});
inline constexpr Id media_file_transfer=id(0xd9e47579,0x930e,0x4427,{0xad,0xfc,0xad,0x80,0xf2,0x90,0xe4,0x70});
inline constexpr Id format_video_info=id(0x05589f80,0xc356,0x11ce,{0xbf,0x01,0x00,0xaa,0x00,0x55,0x59,0x5a});
inline constexpr Id format_wave=id(0x05589f81,0xc356,0x11ce,{0xbf,0x01,0x00,0xaa,0x00,0x55,0x59,0x5a});
inline constexpr Id format_video_info2=id(0xf72a76a0,0xeb0a,0x11d0,{0xac,0xe4,0x00,0x00,0xc0,0xcc,0x16,0xba});
inline constexpr Id format_script=id(0x5c8510f2,0xdebe,0x4ca7,{0xbb,0xa5,0xf0,0x7a,0x10,0x4f,0x8d,0xff});
inline constexpr Id script_two_strings=id(0x82f38a70,0xc29f,0x11d1,{0x97,0xad,0x00,0xa0,0xc9,0x5e,0xa8,0x50});
inline constexpr Id subtype_rgb8=id(0xe436eb7a,0x524f,0x11ce,{0x9f,0x53,0x00,0x20,0xaf,0x0b,0xa7,0x70});
inline constexpr Id subtype_rgb565=id(0xe436eb7b,0x524f,0x11ce,{0x9f,0x53,0x00,0x20,0xaf,0x0b,0xa7,0x70});
inline constexpr Id subtype_rgb555=id(0xe436eb7c,0x524f,0x11ce,{0x9f,0x53,0x00,0x20,0xaf,0x0b,0xa7,0x70});
inline constexpr Id subtype_rgb24=id(0xe436eb7d,0x524f,0x11ce,{0x9f,0x53,0x00,0x20,0xaf,0x0b,0xa7,0x70});
inline constexpr Id subtype_rgb32=id(0xe436eb7e,0x524f,0x11ce,{0x9f,0x53,0x00,0x20,0xaf,0x0b,0xa7,0x70});
inline constexpr Id subtype_pcm=fourcc_guid(1),subtype_float=fourcc_guid(3);

inline void put16(std::vector<std::uint8_t>& out,std::uint32_t v){out.push_back(static_cast<std::uint8_t>(v));out.push_back(static_cast<std::uint8_t>(v>>8));}
inline void put32(std::vector<std::uint8_t>& out,std::uint32_t v){for(unsigned n=0;n<4;++n)out.push_back(static_cast<std::uint8_t>(v>>(n*8)));}
inline void put64(std::vector<std::uint8_t>& out,std::uint64_t v){for(unsigned n=0;n<8;++n)out.push_back(static_cast<std::uint8_t>(v>>(n*8)));}
inline std::uint32_t get32(std::span<const std::uint8_t> bytes,std::size_t at){return at<=bytes.size() && bytes.size()-at>=4?static_cast<std::uint32_t>(bytes[at])|(static_cast<std::uint32_t>(bytes[at+1])<<8)|(static_cast<std::uint32_t>(bytes[at+2])<<16)|(static_cast<std::uint32_t>(bytes[at+3])<<24):0U;}
inline std::uint16_t get16(std::span<const std::uint8_t> bytes,std::size_t at){return at<=bytes.size() && bytes.size()-at>=2?static_cast<std::uint16_t>(bytes[at]|(bytes[at+1]<<8)):0;}
inline std::vector<std::uint8_t> bitmap_header(std::uint32_t w,std::int32_t h,unsigned bits,std::uint32_t compression,std::uint32_t size){
    std::vector<std::uint8_t> out;put32(out,40);put32(out,w);put32(out,static_cast<std::uint32_t>(h));put16(out,1);put16(out,bits);put32(out,compression);put32(out,size);
    put32(out,0);put32(out,0);put32(out,0);put32(out,0);return out;
}
inline std::vector<std::uint8_t> video_info(std::uint32_t w,std::uint32_t h,std::uint32_t bitrate,std::uint64_t frame_time,std::span<const std::uint8_t> bitmap){
    std::vector<std::uint8_t> out;
    for(int n=0;n<2;++n){put32(out,0);put32(out,0);put32(out,w);put32(out,h);} // rcSource、rcTarget
    put32(out,bitrate);put32(out,0);put64(out,frame_time);out.insert(out.end(),bitmap.begin(),bitmap.end());return out;
}
inline MediaType compressed_type(const wm::StreamFormat& stream){
    namespace hd=wm::header_detail;MediaType out;std::span<const std::uint8_t> data(stream.format);
    if(stream.major==mf::asf_detail::audio_media){
        out.major=media_audio;out.subtype=fourcc_guid(get16(data,0));out.fixed=true;out.sample_size=get16(data,12);out.format_type=format_wave;
        // WAVE_FORMAT_EXTENSIBLE：子類型為 SubFormat（cbSize 至少 22）。
        if(get16(data,0)==0xfffeU && data.size()>=40 && get16(data,16)>=22)std::copy_n(data.begin()+24,16,out.subtype.begin());
        out.format.assign(data.begin(),data.end());if(out.format.size()<18)out.format.resize(18,0);
    }else if(stream.major==mf::asf_detail::video_media){
        out.major=media_video;out.temporal=true;out.format_type=format_video_info;
        const std::size_t size=get16(data,9);const auto bitmap=data.size()>=11+size?data.subspan(11,size):std::span<const std::uint8_t>{};
        const auto compression=get32(bitmap,16);out.subtype=fourcc_guid(compression);
        if((compression==0 || compression==3) && bitmap.size()>=40){
            // 未壓縮 RGB：依位元數對應 MEDIASUBTYPE_RGB8／555／565／24／32（16 位元的 BI_BITFIELDS 依紅色遮罩區分 565 與 555），每幀都是完整畫面。
            const auto depth=get16(bitmap,14);const bool five_six_five=compression==3 && bitmap.size()>=52 && get32(bitmap,40)==0xf800U;
            const Id* rgb=depth==8?&subtype_rgb8:depth==16?(five_six_five?&subtype_rgb565:&subtype_rgb555):depth==24?&subtype_rgb24:depth==32?&subtype_rgb32:nullptr;
            if(rgb){
                const auto magnitude=[](std::uint32_t value){const auto v=static_cast<std::int32_t>(value);return static_cast<std::uint64_t>(v<0?-static_cast<std::int64_t>(v):v);};
                std::uint64_t image=get32(bitmap,20);if(!image)image=(magnitude(get32(bitmap,4))*depth+31)/32*4*magnitude(get32(bitmap,8));
                out.subtype=*rgb;out.fixed=true;out.temporal=false;out.sample_size=static_cast<std::uint32_t>(std::min<std::uint64_t>(image,UINT32_MAX));
            }
        }
        out.format=video_info(get32(bitmap,4),static_cast<std::uint32_t>(get32(bitmap,8)),stream.bitrate,stream.frame_time,bitmap);
    }else if(stream.major==hd::command_media){
        out.major=media_script;out.format_type=format_script;out.format.assign(script_two_strings.begin(),script_two_strings.end());
    }else if(stream.major==hd::jfif_media || stream.major==hd::degradable_jpeg_media)out.major=media_image;
    else if(stream.major==hd::file_transfer_media)out.major=media_file_transfer;
    else if(stream.major==hd::binary_media && data.size()>=64){
        std::copy_n(data.begin(),16,out.major.begin());std::copy_n(data.begin()+16,16,out.subtype.begin());
        out.fixed=get32(data,32);out.temporal=get32(data,36);out.sample_size=get32(data,40);std::copy_n(data.begin()+44,16,out.format_type.begin());
        const std::size_t size=get32(data,60);if(size<=data.size()-64)out.format.assign(data.begin()+64,data.begin()+64+static_cast<std::ptrdiff_t>(size));
    }else out.major=stream.major;
    return out;
}
// 寫入器：設定檔串流 → ASF 串流描述（compressed_type 的反向）。音訊保存 WAVEFORMATEX（cbSize 依實際長度修正）；視訊取
// VIDEOINFOHEADER／VIDEOINFOHEADER2 的 BITMAPINFOHEADER（含其後的額外資料）與平均每幀時間；腳本為 Command Media；圖片為 JFIF；
// 其他（含檔案傳輸）以 Binary Media 保存完整的媒體型別。格式不完整時回空值。
inline std::optional<wm::MuxStream> mux_stream(const wm::StreamSettings& s){
    namespace hd=wm::header_detail;const auto& type=s.type;std::span<const std::uint8_t> f(type.format);
    wm::MuxStream out;out.number=s.number;out.bitrate=s.bitrate;out.buffer_window=s.buffer_window;out.name=s.name;out.language=s.language;out.reliable=s.transport==1;
    const auto magnitude=[](std::uint32_t value){const auto v=static_cast<std::int32_t>(value);return static_cast<std::uint32_t>(v<0?-static_cast<std::int64_t>(v):v);};
    if(type.major==media_audio){
        if(type.format_type!=format_wave || f.size()<16)return std::nullopt;
        out.type=mf::asf_detail::audio_media;out.specific.assign(f.begin(),f.begin()+static_cast<std::ptrdiff_t>(std::min<std::size_t>(f.size(),18U+0xffffU)));
        if(out.specific.size()<18)out.specific.resize(18,0);
        const auto extra=out.specific.size()-18;out.specific[16]=static_cast<std::uint8_t>(extra);out.specific[17]=static_cast<std::uint8_t>(extra>>8);
    }else if(type.major==media_video){
        std::size_t at=0;if(type.format_type==format_video_info)at=48;else if(type.format_type==format_video_info2)at=72;else return std::nullopt;
        if(f.size()<at+40)return std::nullopt;
        const auto bitmap=f.subspan(at,std::min<std::size_t>(f.size()-at,0xffff));
        out.type=mf::asf_detail::video_media;out.video=true;out.frame_time=mf::asf_detail::le(f,40,8);
        put32(out.specific,get32(bitmap,4));put32(out.specific,magnitude(get32(bitmap,8)));
        out.specific.push_back(2);put16(out.specific,static_cast<std::uint16_t>(bitmap.size()));out.specific.insert(out.specific.end(),bitmap.begin(),bitmap.end());
    }else if(type.major==media_script)out.type=hd::command_media;
    else if(type.major==media_image){
        out.type=hd::jfif_media;std::uint32_t w=0,h=0;
        if(type.format_type==format_video_info && f.size()>=48+40){w=get32(f,52);h=magnitude(get32(f,56));}
        put32(out.specific,w);put32(out.specific,h);put32(out.specific,0);
    }else{
        if(type.major==Id{} || type.format.size()>UINT32_MAX-64U)return std::nullopt;
        out.type=hd::binary_media;auto& b=out.specific;
        b.insert(b.end(),type.major.begin(),type.major.end());b.insert(b.end(),type.subtype.begin(),type.subtype.end());
        put32(b,type.fixed?1U:0U);put32(b,type.temporal?1U:0U);put32(b,type.sample_size);b.insert(b.end(),type.format_type.begin(),type.format_type.end());
        put32(b,static_cast<std::uint32_t>(type.format.size()));b.insert(b.end(),type.format.begin(),type.format.end());
    }
    return out;
}
}
