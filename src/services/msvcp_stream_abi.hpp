#pragma once
#include "x64arm/windows_abi.hpp"
#include "msvcp_streambuf_cursor.hpp"
#include "msvcp_streambuf_position.hpp"
#include "msvcp_ios_access.hpp"
#include "msvcp_iostream_vbtables.hpp"
#include "msvcp_filebuf_layout.hpp"

namespace x64arm::msvcp_detail {
inline constexpr unsigned stream_version(std::string_view dll){
    if(dll=="msvcp60.dll")return 60;
    if(dll=="msvcp70.dll")return 70;
    if(dll=="msvcp71.dll")return 71;
    if(dll=="msvcp80.dll")return 80;
    if(dll=="msvcp90.dll")return 90;
    if(dll=="msvcp100.dll")return 100;
    if(dll=="msvcp110.dll")return 110;
    if(dll=="msvcp120.dll" || dll=="msvcp120_app.dll")return 120;
    if(dll=="msvcp140.dll" || dll=="msvcp_win.dll")return 140;
    return 0;
}
// VC10 與 VC14 共用操作語義；ABI 差異只在此描述。VC14 streambuf 不含 VC10 的鎖指標。
// x86 的 ios_base 因含 8 位元組 streamsize，虛擬表指標後補齊到 8：VC10／VC14 的 _Mystate 皆在 12、_Fmtfl 在 20
// （VC14 實際程式內嵌碼讀 _Fmtfl 於 0x14、_Wide 於 0x20）；VC9 的 streamsize 為 int，沒有這段補齊。
// VC12（msvcp120）的 streambuf、facet 虛擬表、ios_base 與虛擬基底位移都與 VC14 相同，只有 locale 物件仍是 VC10 的
// 單一 _Locimp 指標（位於 +0、大小一個指標）：compact_locale 只改 locale 物件版面，其餘沿用 modern。
struct StreamAbi {
    bool modern{},legacy{},compact_locale{};
    unsigned version{};
    unsigned element{2},p{},state{},flags{},precision{},width{},locale{},ios_size{},buffer_size{};
    explicit StreamAbi(bool x86,bool vc14=false,unsigned characters=2,bool vc9=false,bool vc12=false,unsigned target_version=0):modern(vc14),legacy(vc9),compact_locale(vc14 && vc12),version(target_version?target_version:vc9?90U:vc14?(vc12?120U:140U):100U),element(characters),p(x86?4U:8U),
        state(msvcp_ios::Layout{p,version}.state()),flags(state+8),precision(msvcp_ios::Layout{p,version}.precision()),width(msvcp_ios::Layout{p,version}.width()),
        locale(msvcp_ios::Layout{p,version}.locale()),ios_size(msvcp_ios::Layout{p,version}.buffer()),buffer_size(buffer_layout().locale()+p){}
    template<class ReadPointer>
    std::uint64_t legacy_locale_name(std::uint64_t ios,std::uint64_t classic,ReadPointer ptr)const{
        return legacy_locimp_name(version==60?ios+locale:ptr(ios+locale),classic,ptr);
    }
    template<class ReadPointer>
    std::uint64_t legacy_locimp_name(std::uint64_t loc,std::uint64_t classic,ReadPointer ptr)const{
        const auto imp=loc?ptr(loc):0;
        if(!imp || imp==classic)return 0;
        // _Locimp 的名稱欄位為 basic_string<char>，其 allocator 之後才是字元儲存區。
        const auto data=imp+4*p+8+p;
        if(version==60 || ptr(data+16+p)>=16)return ptr(data);
        return data;
    }
    unsigned array_head()const{return width+msvcp_ios::Layout{p,version}.count_bytes();}
    unsigned callback_head()const{return array_head()+p;}
    unsigned count_offset()const{return legacy?p:8U;}
    std::uint8_t stream_bits()const{return static_cast<std::uint8_t>(legacy?p*8:64U);}
    unsigned slot(unsigned vc10_slot)const{return msvcp_streambuf::virtual_slot(version,vc10_slot);}
    unsigned file_pointer()const{return version<=90?msvcp_filebuf::file_offset(version,p):buffer_size+(p==4?16U:24U);}
    unsigned file_size()const{return file_pointer()+p;}
    msvcp_streambuf::Layout buffer_layout()const{return {p,msvcp_streambuf::has_lock(version)};}
    unsigned first(bool put=false)const{return buffer_layout().first(put);}
    unsigned first_indirect(bool put=false)const{return buffer_layout().first_indirect(put);}
    unsigned next(bool put=false)const{return buffer_layout().next(put);}
    unsigned next_indirect(bool put=false)const{return buffer_layout().next_indirect(put);}
    unsigned count(bool put=false)const{return buffer_layout().count(put);}
    unsigned count_indirect(bool put=false)const{return buffer_layout().count_indirect(put);}
    unsigned buffer_locale()const{return buffer_layout().locale();}
    unsigned ostream_base()const{return msvcp_iostream::ios_offset(msvcp_iostream::Owner::Output,version,p);}
    unsigned istream_base()const{return msvcp_iostream::ios_offset(msvcp_iostream::Owner::Input,version,p);}
    unsigned iostream_base()const{return msvcp_iostream::ios_offset(msvcp_iostream::Owner::Both,version,p);}
    unsigned locale_pointer()const{return modern && !compact_locale?p:0U;}
    unsigned locale_size()const{return modern && !compact_locale?2*p:p;}
    unsigned variant()const{return compact_locale?1U:0U;} // 0＝VC14、1＝VC12 的各自常駐物件與虛擬表
    unsigned facet_slot(unsigned vc10_slot)const{return vc10_slot+(modern?2U:0U);}
    std::uint8_t reference_bits()const{return static_cast<std::uint8_t>(modern?32U:p*8);}
    std::uint32_t eof()const{return element==1?UINT32_MAX:0xffffU;}
    std::uint32_t int_mask()const{return element==1?UINT32_MAX:0xffffU;}
    std::uint8_t character_bits()const{return static_cast<std::uint8_t>(element*8);}
};
// STL 的 C 匯出名稱不含類別字樣，由此併入 VC10／VC14 共用流程。
inline bool c_export(std::string_view name){
    return name=="_Getctype" || name=="_Getcvt" || name=="_Lock_shared_ptr_spin_lock" || name=="_Unlock_shared_ptr_spin_lock";
}
inline bool vc12(std::string_view family){return family=="msvcp120.dll" || family=="internal-msvcp120";}
inline bool vc12(const WindowsServiceDescriptor& service){return vc12(service.family);}
inline bool modern(const WindowsServiceDescriptor& service){return service.family=="msvcp140.dll" || service.family=="internal-msvcp140" || vc12(service);}
// 各版本的匯出 DLL 與內部虛擬函式家族；VC12 物件的虛擬表指向自己的內部家族，派送時才取得 VC12 版面。
inline const char* modern_dll(unsigned variant){return variant?"msvcp120.dll":"msvcp140.dll";}
inline const char* modern_internal(unsigned variant){return variant?"internal-msvcp120":"internal-msvcp140";}
inline unsigned element(const WindowsServiceDescriptor& service){
    // VC9／VC10 基底 streambuf 的內部虛擬表依字元型別分開：DStream…（char）、WStream…（寬字元）。
    if((service.family=="internal-msvcp90" || service.family=="internal-msvcp100") && (service.symbol.starts_with("DStream") || service.symbol.starts_with("WStream")))return service.symbol[0]=='D'?1U:2U;
    if(service.family=="internal-msvcp90")return 1U;
    if(service.family=="internal-msvcp140" || service.family=="internal-msvcp120")return service.symbol.starts_with('D')?1U:2U;
    return service.symbol.find("basic_streambuf@D")!=service.symbol.npos || service.symbol.find("basic_ios@D")!=service.symbol.npos ||
        service.symbol.find("basic_istream@D")!=service.symbol.npos || service.symbol.find("basic_ostream@D")!=service.symbol.npos ||
        service.symbol.find("basic_iostream@D")!=service.symbol.npos || service.symbol.find("ctype@D")!=service.symbol.npos ||
        service.symbol.find("time_put@D")!=service.symbol.npos || service.symbol.find("time_get@D")!=service.symbol.npos || service.symbol.find("codecvt@DD")!=service.symbol.npos ||
        service.symbol.find("num_put@D")!=service.symbol.npos || service.symbol.find("num_get@D")!=service.symbol.npos || service.symbol.find("numpunct@D")!=service.symbol.npos ||
        service.symbol.find("numpunct_byname@D")!=service.symbol.npos || service.symbol.find("basic_ifstream@D")!=service.symbol.npos ||
        service.symbol.find("basic_filebuf@D")!=service.symbol.npos?1U:2U;
}
inline unsigned legacy_version(std::string_view family){
    if(family=="internal-msvcp90")return 90;
    const unsigned ver=stream_version(family);return ver<=90?ver:0;
}
inline StreamAbi abi(bool x86,const WindowsServiceDescriptor& service,bool is_modern,unsigned characters){
    const auto version=legacy_version(service.family);
    return StreamAbi(x86,is_modern,characters,version!=0,vc12(service) || (is_modern && stream_version(service.family)==110),version?version:stream_version(service.family));
}
inline StreamAbi abi(bool x86,const WindowsServiceDescriptor& service){return abi(x86,service,modern(service),element(service));}
}
