#include "builtin_pe_images.hpp"
#include "guest_atl_thunk_code.hpp"
#include "guest_cabinet_version_code.hpp"
#include "guest_comcat_code.hpp"
#include "guest_d2d_device_code.hpp"
#include "guest_dcomp_device_code.hpp"
#include "guest_mf_readwrite_code.hpp"
#include "guest_mf_presentation_clock_code.hpp"
#include "guest_mf_sample_copier_code.hpp"
#include "guest_mf_audio_sink_code.hpp"
#include "guest_mf_audio_renderer_code.hpp"
#include "guest_mf_video_renderer_code.hpp"
#include "guest_mf_topology_code.hpp"
#include "guest_mf_source_plugins_code.hpp"
#include "guest_ddraw_clipper_code.hpp"
#include "guest_dciman_code.hpp"
#include "guest_executive_list_code.hpp"
#include "guest_mapi_packed_code.hpp"
#include "guest_quartz_volume_code.hpp"
#include "guest_ndr_full_pointer_code.hpp"
#include "guest_pcap_catalog_code.hpp"
#include "guest_sdb_codec_code.hpp"
#include "guest_shell_link_code.hpp"
#include "guest_packager_code.hpp"
#include "guest_msasn1_code.hpp"
#include "guest_odbc_installer_code.hpp"
#include "guest_odbc_manager_code.hpp"
#include "guest_cm_range_code.hpp"
#include "guest_cmd_code.hpp"
#include "guest_winsqlite3_code.hpp"
#include "guest_olecli32_code.hpp"
#include "guest_mfc140_code.hpp"
#include "guest_mfc140u_code.hpp"
#include "guest_msvcirt_code.hpp"
#include "guest_stl_atomic_wait_code.hpp"
#include "guest_vcomp_legacy_code.hpp"
#include "guest_vcomp_vector_code.hpp"
#include "guest_vccorlib140_code.hpp"
#include "guest_vc_strstream_code.hpp"
#include "guest_winrt_property_code.hpp"
#include "guest_winrt_streams_code.hpp"
#include "guest_winrt_system_code.hpp"
#include "guest_winhttp_request_code.hpp"
#include "guest_wing_code.hpp"
#include "x64arm/pe_loader.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/windows_system_paths.hpp"
#include <algorithm>
#include <array>
#include <charconv>

namespace x64arm::detail {
namespace {
using Bytes = std::span<const std::uint8_t>;
struct BuiltinImage {
    std::string_view module;
    Bytes x86,x64;
};
// 同版面沿用一份客體程式，PE 匯出目錄保留各 DLL 的正式名稱。
// 載入器分別映射各版本的可寫資料、執行緒狀態及卸載回呼。
template<std::size_t N,std::size_t L>
consteval auto vcomp_module(std::array<std::uint8_t,N> image,const char (&name)[L]){
    constexpr char placeholder[]="vcomp000.dll";
    static_assert(L<=sizeof(placeholder));
    for(std::size_t i=0;i+sizeof(placeholder)<=N;++i){
        if(image[i]!='v')continue;
        if(!std::equal(std::begin(placeholder),std::end(placeholder),image.begin()+i))continue;
        std::fill_n(image.begin()+i,sizeof(placeholder),0);
        std::copy_n(name,L,image.begin()+i);
        // 未簽章的一般 DLL 可省略 PE checksum；模板的校驗和只適用原名稱。
        const auto pe=image[0x3c] | (unsigned(image[0x3d])<<8);
        std::fill_n(image.begin()+pe+24+64,4,0);
        return image;
    }
    throw "VCOMP 映像缺少匯出目錄名稱";
}
#define VCOMP_IMAGE(id,profile,dll) \
    constexpr auto id##_32=vcomp_module(profile::image_x86,dll); \
    constexpr auto id##_64=vcomp_module(profile::image_x64,dll); \
    constexpr BuiltinImage id{dll,id##_32,id##_64};
VCOMP_IMAGE(vc8,vcomp_legacy,"vcomp.dll")
VCOMP_IMAGE(vc9,vcomp_legacy,"vcomp90.dll")
VCOMP_IMAGE(vc10,vcomp_legacy,"vcomp100.dll")
VCOMP_IMAGE(vc11,vcomp_vector,"vcomp110.dll")
VCOMP_IMAGE(vc12,vcomp_vector,"vcomp120.dll")
#undef VCOMP_IMAGE
const std::array images{BuiltinImage{"atlthunk.dll",atl_thunk::image_x86,atl_thunk::image_x64},
    BuiltinImage{"applejuice-strstream60.dll",vc_strstream::vc60_x86,vc_strstream::vc60_x64},
    BuiltinImage{"applejuice-strstream70.dll",vc_strstream::vc70_x86,{}},
    BuiltinImage{"applejuice-strstream71.dll",vc_strstream::vc71_x86,{}},
    BuiltinImage{"applejuice-strstream80.dll",vc_strstream::vc80_x86,vc_strstream::vc80_x64},
    BuiltinImage{"applejuice-strstream90.dll",vc_strstream::vc90_x86,vc_strstream::vc90_x64},
    BuiltinImage{"applejuice-cm-range.dll",cm_range::image_x86,cm_range::image_x64},
    BuiltinImage{"applejuice-cabinet-version.dll",cabinet_version::image_x86,cabinet_version::image_x64},
    BuiltinImage{"applejuice-ddraw.dll",ddraw_clipper::image_x86,ddraw_clipper::image_x64},
    BuiltinImage{"dciman32.dll",dciman::image_x86,dciman::image_x64},
    BuiltinImage{"applejuice-d2d-device.dll",d2d_device::image_x86,d2d_device::image_x64},
    BuiltinImage{"applejuice-dcomp-device.dll",dcomp_device::image_x86,dcomp_device::image_x64},
    BuiltinImage{"applejuice-mf-readwrite.dll",mf_readwrite::image_x86,mf_readwrite::image_x64},
    BuiltinImage{"applejuice-mf-presentation-clock.dll",mf_presentation_clock::image_x86,mf_presentation_clock::image_x64},
    BuiltinImage{"applejuice-mf-sample-copier.dll",mf_sample_copier::image_x86,mf_sample_copier::image_x64},
    BuiltinImage{"applejuice-mf-audio-sink.dll",mf_audio_sink::image_x86,mf_audio_sink::image_x64},
    BuiltinImage{"applejuice-mf-audio-renderer.dll",mf_audio_renderer::image_x86,mf_audio_renderer::image_x64},
    BuiltinImage{"applejuice-mf-video-renderer.dll",mf_video_renderer::image_x86,mf_video_renderer::image_x64},
    BuiltinImage{"applejuice-mf-topology.dll",mf_topology::image_x86,mf_topology::image_x64},
    BuiltinImage{"applejuice-mf-source-plugins.dll",mf_source_plugins::image_x86,mf_source_plugins::image_x64},
    BuiltinImage{"applejuice-executive.dll",executive_list::image_x86,executive_list::image_x64},
    BuiltinImage{"applejuice-pcap.dll",pcap_catalog::image_x86,pcap_catalog::image_x64},
    BuiltinImage{"applejuice-sdb-codec.dll",sdb_codec::image_x86,sdb_codec::image_x64},
    BuiltinImage{"applejuice-quartz-volume.dll",quartz_volume::image_x86,quartz_volume::image_x64},
    BuiltinImage{"applejuice-ndr.dll",ndr_full_pointer::image_x86,ndr_full_pointer::image_x64},
    BuiltinImage{"applejuice-mapi-props.dll",mapi_packed::image_x86,mapi_packed::image_x64},
    BuiltinImage{"applejuice-winrt-foundation.dll",winrt_property::image_x86,winrt_property::image_x64},
    BuiltinImage{"applejuice-winrt-streams.dll",winrt_streams::image_x86,winrt_streams::image_x64},
    BuiltinImage{"applejuice-shell-link.dll",shell_link::image_x86,shell_link::image_x64},
    BuiltinImage{"packager.dll",packager::image_x86,packager::image_x64},
    BuiltinImage{"applejuice-winrt-system.dll",winrt_system::image_x86,winrt_system::image_x64},
    BuiltinImage{"applejuice-winhttp-request.dll",winhttp_request::image_x86,winhttp_request::image_x64},
    BuiltinImage{"wing32.dll",wing::image_x86,wing::image_x64},
    BuiltinImage{"msasn1.dll",msasn1::image_x86,msasn1::image_x64},
    BuiltinImage{"odbccp32.dll",odbc_installer::image_x86,odbc_installer::image_x64},
    BuiltinImage{"odbc32.dll",odbc_manager::image_x86,odbc_manager::image_x64},
    BuiltinImage{"comcat.dll",comcat::image_x86,comcat::image_x64},
    BuiltinImage{"msvcp140_atomic_wait.dll",stl_atomic_wait::image_x86,stl_atomic_wait::image_x64},
    BuiltinImage{"vccorlib140.dll",vccorlib140::image_x86,vccorlib140::image_x64},
    BuiltinImage{"winsqlite3.dll",winsqlite3::image_x86,winsqlite3::image_x64},
    BuiltinImage{"mfc140.dll",mfc140::image_x86,{}},
    BuiltinImage{"mfc140u.dll",mfc140u::image_x86,{}},
    BuiltinImage{"msvcirt.dll",msvcirt::image_x86,msvcirt::image_x64},BuiltinImage{"olecli32.dll",olecli32::image_x86,{}},vc8,vc9,vc10,vc11,vc12};

auto find_image(std::string_view module) {
    return std::find_if(images.begin(),images.end(),[&](const auto& image){return image.module==module;});
}
}

std::span<const std::uint8_t> builtin_pe_bytes(std::string_view module, bool x86) {
    const auto entry=find_image(module);
    if(entry==images.end())return {};
    return x86?entry->x86:entry->x64;
}

BuiltinProgram builtin_program_at(std::u16string_view path, bool caller_x86) {
    const std::u16string_view root=windows_directory;
    if(path.size()<=root.size() ||
        !std::equal(root.begin(),root.end(),path.begin(),
                    [](char16_t a,char16_t b){return unicode_case_unit(a,false)==unicode_case_unit(b,false);}))
        return {};
    const auto tail=path.substr(root.size());
    const auto equal=[&](std::u16string_view name){
        return std::equal(name.begin(),name.end(),tail.begin(),tail.end(),
                          [](char16_t a,char16_t b){return a==unicode_case_unit(b,false);});
    };
    if(equal(u"\\system32\\cmd.exe"))return {"cmd.exe",caller_x86};
    if(equal(u"\\syswow64\\cmd.exe"))return {"cmd.exe",true};
    if(caller_x86 && equal(u"\\sysnative\\cmd.exe"))return {"cmd.exe",false};
    return {};
}

std::span<const std::uint8_t> builtin_program_bytes(std::string_view program, bool x86) {
    if (program=="cmd.exe")
        return x86?std::span<const std::uint8_t>{cmd_program::image_x86}:std::span<const std::uint8_t>{cmd_program::image_x64};
    return {};
}

bool builtin_pe_has_export(std::string_view module, std::string_view symbol, bool x86) {
    const auto entry=find_image(module);
    if(entry==images.end() || (x86?entry->x86:entry->x64).empty())return false;
    // 盤點直接查實際映像的 EAT，名稱與序號沿用一般 PE 的解析結果。
    static const auto tables=[] {
        std::array<std::array<PeInventory,2>,images.size()> result;
        for(std::size_t i=0;i<images.size();++i){
            if(!images[i].x86.empty())result[i][0]=inspect_pe_image(images[i].x86);
            if(!images[i].x64.empty())result[i][1]=inspect_pe_image(images[i].x64);
        }
        return result;
    }();
    const auto& exports=tables[static_cast<std::size_t>(entry-images.begin())][x86?0:1];
    if(!symbol.starts_with('#'))return exports.export_names.contains(std::string(symbol));
    symbol.remove_prefix(1);
    std::uint16_t ordinal{};
    const auto [end,error]=std::from_chars(symbol.data(),symbol.data()+symbol.size(),ordinal);
    return error==std::errc{} && end==symbol.data()+symbol.size() && exports.export_ordinals.contains(ordinal);
}
}
