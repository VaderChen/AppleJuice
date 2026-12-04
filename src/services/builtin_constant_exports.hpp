#pragma once
#include "ansi_codepage.hpp"
#include "windows_locale_data.hpp"
#include "crt_library.hpp"
#include "x64arm/windows_guid.hpp"
#include "msvcp_numeric_limits.hpp"
#include "concrt_runtime_helpers.hpp"
namespace x64arm::detail {
// 不可變資料與可呼叫服務分別發布；資料保持真正的 PE RVA 及唯讀頁面。
inline std::span<const msvcp_numeric::Constant> builtin_constant_exports(std::string_view family){
    static const msvcp_numeric::Constant crt[]{{"_HUGE",0x7ff0000000000000ULL,8}};
    // Windows SCARD_IO_REQUEST：DWORD protocol、DWORD length，x86／x64 都是 8 bytes。
    static constexpr msvcp_numeric::Constant smart_card[]{
        {"g_rgSCardRawPci",0x0000000800010000ULL,8},
        {"g_rgSCardT0Pci",0x0000000800000001ULL,8},
        {"g_rgSCardT1Pci",0x0000000800000002ULL,8},
    };
    if(family=="winscard.dll")return smart_card;
    // ntdll 的 NLS 資料匯出：與 GetACP／GetOEMCP 相同的程序碼頁（UTF-8 與 DBCS 碼頁皆屬多位元組碼頁）。
    static thread_local msvcp_numeric::Constant nls[]{{"NlsAnsiCodePage",65001,2},{"NlsMbCodePageTag",1,1},{"NlsMbOemCodePageTag",1,1}};
    if(family=="ntdll.dll"){
        const auto page=process_ansi_codepage();
        if(nls[0].value!=page){
            nls[0].value=page;
            const auto info=windows_nls_codepage(page);
            nls[1].value=nls[2].value=info && info->maximum_character_bytes>1;
        }
        return nls;
    }
    if(family=="ntoskrnl.exe"){
        // 指標佔用客體原生寬度；裝載器在 .mdata 的 RVA 確定後填入客體位址。
        static thread_local msvcp_numeric::Constant kernel_nls[]{{"NlsOemCodePage",0,2},{"NlsLeadByteInfo",0,8},{"NlsOemLeadByteInfo",0,8},{"KeNumberProcessors",0,1}};
        kernel_nls[0].value=process_ansi_codepage();
        return kernel_nls;
    }
    if(const auto numeric=msvcp_numeric::module_constants(family);!numeric.empty())return numeric;
    if(crt_library(family))return crt;
    return {};
}
// GUID 與匯出的查找表都放在所屬模組的 .rdata。每個區塊保留 16 位元組倍數的空間。
struct ReadonlyBlock {
    std::string_view name;
    std::array<std::uint8_t,16> bytes;
    std::span<const std::uint8_t> table{};
    std::span<const std::uint8_t> contents() const {return table.empty()?std::span<const std::uint8_t>{bytes}:table;}
    std::size_t storage_size() const {return (contents().size()+15)&~std::size_t{15};}
};
inline std::size_t readonly_block_size(std::span<const ReadonlyBlock> blocks){
    std::size_t total=0;
    for(const auto& block:blocks)total+=block.storage_size();
    return total;
}
constexpr std::array<std::uint8_t,16> guid_bytes(std::uint32_t a,std::uint16_t b,std::uint16_t c,std::array<std::uint8_t,8> d){
    return {static_cast<std::uint8_t>(a),static_cast<std::uint8_t>(a>>8),static_cast<std::uint8_t>(a>>16),static_cast<std::uint8_t>(a>>24),
        static_cast<std::uint8_t>(b),static_cast<std::uint8_t>(b>>8),static_cast<std::uint8_t>(c),static_cast<std::uint8_t>(c>>8),d[0],d[1],d[2],d[3],d[4],d[5],d[6],d[7]};
}
inline std::span<const ReadonlyBlock> builtin_readonly_blocks(std::string_view family){
    static constexpr auto reverse=[]{
        std::array<std::uint8_t,256> table{};
        for(unsigned i=1;i<table.size();++i)table[i]=static_cast<std::uint8_t>((table[i>>1]>>1)|((i&1U)<<7));
        return table;
    }();
    static constexpr ReadonlyBlock concurrency[]{{concrt_helpers::reverse_table,{},reverse}};
    if(family!="msvcp120_app.dll" && concrt_helpers::supplies_table(family))return concurrency;
    static constexpr ReadonlyBlock kernel[]{{"KeTickCount",{}}};
    if(family=="ntoskrnl.exe")return kernel;
    static constexpr ReadonlyBlock oleacc[]{
        {"IID_IAccessible",guid_bytes(0x618736e0,0x3c3d,0x11cf,{0x81,0x0c,0x00,0xaa,0x00,0x38,0x9b,0x71})},
        {"IID_IAccessibleHandler",guid_bytes(0x03022430,0xabc4,0x11d0,{0xbd,0xe2,0x00,0xaa,0x00,0x1a,0x19,0x53})},
        {"LIBID_Accessibility",guid_bytes(0x1ea4dbf0,0x3c3b,0x11cf,{0x81,0x0c,0x00,0xaa,0x00,0x38,0x9b,0x71})}};
    static constexpr ReadonlyBlock riched[]{
        {"IID_IRichEditOle",guid_bytes(0x00020d00,0,0,{0xc0,0,0,0,0,0,0,0x46})},
        {"IID_IRichEditOleCallback",guid_bytes(0x00020d03,0,0,{0xc0,0,0,0,0,0,0,0x46})},
        {"IID_ITextHost",guid_bytes(0x13e670f4,0x1a5a,0x11cf,{0xab,0xeb,0x00,0xaa,0x00,0xb6,0x5e,0xa1})},
        {"IID_ITextHost2",guid_bytes(0x13e670f5,0x1a5a,0x11cf,{0xab,0xeb,0x00,0xaa,0x00,0xb6,0x5e,0xa1})},
        {"IID_ITextServices",guid_bytes(0x8d33f740,0xcf58,0x11ce,{0xa8,0x9d,0x00,0xaa,0x00,0x6c,0xad,0xc5})}};
    static constexpr ReadonlyBlock avi[]{
        {"CLSID_AVISimpleUnMarshal",ole_standard_guid(0x20009)},
        {"IID_IAVIFile",ole_standard_guid(0x20020)},{"IID_IAVIStream",ole_standard_guid(0x20021)},
        {"IID_IGetFrame",ole_standard_guid(0x20023)},{"IID_IAVIEditStream",ole_standard_guid(0x20024)}
    };
    if(family=="avifil32.dll")return avi;
    if(family=="oleacc.dll")return oleacc;
    if(family=="riched20.dll")return riched;
    // Msftedit 自行匯出前兩個 OLE IID，文字服務與宿主 IID 由 Riched20 提供。
    if(family=="msftedit.dll")return std::span{riched}.first<2>();
    return {};
}
inline constexpr std::uint32_t builtin_constant_rva=4096;
}
