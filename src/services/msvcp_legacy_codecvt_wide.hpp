#pragma once
#include <array>
#include <string_view>
namespace x64arm::msvcp_legacy_cvt {
enum class Kind {Base,Char,Ushort,Wide};
enum class Op {Info,Named,Construct,Destroy,Closure,Init,Category,Noconv,Encoding,Max,In,Out,Unshift,Length};
struct Entry {std::string_view win32,win64;Kind kind;Op op;unsigned first,last,arguments;};
inline constexpr Entry entries[]{
    {"??_Fcodecvt_base@std@@QAEXXZ","??_Fcodecvt_base@std@@QEAAXXZ",Kind::Base,Op::Closure,60,90,0},
    {"??0codecvt_base@std@@QAE@I@Z","??0codecvt_base@std@@QEAA@_K@Z",Kind::Base,Op::Construct,60,90,1},
    {"??1codecvt_base@std@@UAE@XZ","??1codecvt_base@std@@UEAA@XZ",Kind::Base,Op::Destroy,60,90,0},
    {"?_Getcat@?$codecvt@DDH@std@@SAIPAPBVfacet@locale@2@@Z","?_Getcat@?$codecvt@DDH@std@@SA_KPEAPEBVfacet@locale@2@@Z",Kind::Char,Op::Category,70,80,1},
    {"?_Getcat@?$codecvt@DDH@std@@SAIPAPBVfacet@locale@2@PBV42@@Z","?_Getcat@?$codecvt@DDH@std@@SA_KPEAPEBVfacet@locale@2@PEBV42@@Z",Kind::Char,Op::Category,90,90,2},
    {"?_Getcat@?$codecvt@DDH@std@@SAIXZ","?_Getcat@?$codecvt@DDH@std@@SA_KXZ",Kind::Char,Op::Category,60,60,0},
    {"??_F?$codecvt@DDH@std@@QAEXXZ","??_F?$codecvt@DDH@std@@QEAAXXZ",Kind::Char,Op::Closure,60,90,0},
    {"??0?$codecvt@DDH@std@@QAE@I@Z","??0?$codecvt@DDH@std@@QEAA@_K@Z",Kind::Char,Op::Construct,60,90,1},
    {"??1?$codecvt@DDH@std@@MAE@XZ","??1?$codecvt@DDH@std@@MEAA@XZ",Kind::Char,Op::Destroy,70,90,0},
    {"??1?$codecvt@DDH@std@@UAE@XZ","??1?$codecvt@DDH@std@@UEAA@XZ",Kind::Char,Op::Destroy,60,60,0},
    {"??0?$codecvt@DDH@std@@QAE@ABV_Locinfo@1@I@Z","??0?$codecvt@DDH@std@@QEAA@AEBV_Locinfo@1@_K@Z",Kind::Char,Op::Info,60,90,2},
    {"?_Init@?$codecvt@DDH@std@@IAEXABV_Locinfo@2@@Z","?_Init@?$codecvt@DDH@std@@IEAAXAEBV_Locinfo@2@@Z",Kind::Char,Op::Init,60,90,1},
    {"?_Getcat@?$codecvt@GDH@std@@SAIPAPBVfacet@locale@2@@Z","?_Getcat@?$codecvt@GDH@std@@SA_KPEAPEBVfacet@locale@2@@Z",Kind::Ushort,Op::Category,70,80,1},
    {"?_Getcat@?$codecvt@GDH@std@@SAIPAPBVfacet@locale@2@PBV42@@Z","?_Getcat@?$codecvt@GDH@std@@SA_KPEAPEBVfacet@locale@2@PEBV42@@Z",Kind::Ushort,Op::Category,90,90,2},
    {"?_Getcat@?$codecvt@GDH@std@@SAIXZ","?_Getcat@?$codecvt@GDH@std@@SA_KXZ",Kind::Ushort,Op::Category,60,60,0},
    {"??_F?$codecvt@GDH@std@@QAEXXZ","??_F?$codecvt@GDH@std@@QEAAXXZ",Kind::Ushort,Op::Closure,60,90,0},
    {"??0?$codecvt@GDH@std@@QAE@I@Z","??0?$codecvt@GDH@std@@QEAA@_K@Z",Kind::Ushort,Op::Construct,60,90,1},
    {"??1?$codecvt@GDH@std@@MAE@XZ","??1?$codecvt@GDH@std@@MEAA@XZ",Kind::Ushort,Op::Destroy,70,90,0},
    {"??1?$codecvt@GDH@std@@UAE@XZ","??1?$codecvt@GDH@std@@UEAA@XZ",Kind::Ushort,Op::Destroy,60,60,0},
    {"?do_encoding@?$codecvt@GDH@std@@MBEHXZ","?do_encoding@?$codecvt@GDH@std@@MEBAHXZ",Kind::Ushort,Op::Encoding,60,80,0},
    {"?do_in@?$codecvt@GDH@std@@MBEHAAHPBD1AAPBDPAG3AAPAG@Z","?do_in@?$codecvt@GDH@std@@MEBAHAEAHPEBD1AEAPEBDPEAG3AEAPEAG@Z",Kind::Ushort,Op::In,60,90,7},
    {"??0?$codecvt@GDH@std@@QAE@ABV_Locinfo@1@I@Z","??0?$codecvt@GDH@std@@QEAA@AEBV_Locinfo@1@_K@Z",Kind::Ushort,Op::Info,60,90,2},
    {"?_Init@?$codecvt@GDH@std@@IAEXABV_Locinfo@2@@Z","?_Init@?$codecvt@GDH@std@@IEAAXAEBV_Locinfo@2@@Z",Kind::Ushort,Op::Init,60,90,1},
    {"?do_length@?$codecvt@GDH@std@@MBEHAAHPBG1I@Z","?do_length@?$codecvt@GDH@std@@MEBAHAEAHPEBG1_K@Z",Kind::Ushort,Op::Length,60,60,4},
    {"?do_length@?$codecvt@GDH@std@@MBEHABHPBD1I@Z","?do_length@?$codecvt@GDH@std@@MEBAHAEBHPEBD1_K@Z",Kind::Ushort,Op::Length,70,90,4},
    {"?do_max_length@?$codecvt@GDH@std@@MBEHXZ","?do_max_length@?$codecvt@GDH@std@@MEBAHXZ",Kind::Ushort,Op::Max,60,90,0},
    {"??0?$codecvt@GDH@std@@IAE@PBDI@Z","??0?$codecvt@GDH@std@@IEAA@PEBD_K@Z",Kind::Ushort,Op::Named,80,90,2},
    {"?do_always_noconv@?$codecvt@GDH@std@@MBE_NXZ","?do_always_noconv@?$codecvt@GDH@std@@MEBA_NXZ",Kind::Ushort,Op::Noconv,60,90,0},
    {"?do_out@?$codecvt@GDH@std@@MBEHAAHPBG1AAPBGPAD3AAPAD@Z","?do_out@?$codecvt@GDH@std@@MEBAHAEAHPEBG1AEAPEBGPEAD3AEAPEAD@Z",Kind::Ushort,Op::Out,60,90,7},
    {"?do_unshift@?$codecvt@GDH@std@@MBEHAAHPAD1AAPAD@Z","?do_unshift@?$codecvt@GDH@std@@MEBAHAEAHPEAD1AEAPEAD@Z",Kind::Ushort,Op::Unshift,70,90,4},
    {"?_Getcat@?$codecvt@_WDH@std@@SAIPAPBVfacet@locale@2@@Z","?_Getcat@?$codecvt@_WDH@std@@SA_KPEAPEBVfacet@locale@2@@Z",Kind::Wide,Op::Category,70,80,1},
    {"?_Getcat@?$codecvt@_WDH@std@@SAIPAPBVfacet@locale@2@PBV42@@Z","?_Getcat@?$codecvt@_WDH@std@@SA_KPEAPEBVfacet@locale@2@PEBV42@@Z",Kind::Wide,Op::Category,90,90,2},
    {"??_F?$codecvt@_WDH@std@@QAEXXZ","??_F?$codecvt@_WDH@std@@QEAAXXZ",Kind::Wide,Op::Closure,70,90,0},
    {"??0?$codecvt@_WDH@std@@QAE@I@Z","??0?$codecvt@_WDH@std@@QEAA@_K@Z",Kind::Wide,Op::Construct,70,90,1},
    {"??1?$codecvt@_WDH@std@@MAE@XZ","??1?$codecvt@_WDH@std@@MEAA@XZ",Kind::Wide,Op::Destroy,70,90,0},
    {"?do_encoding@?$codecvt@_WDH@std@@MBEHXZ","?do_encoding@?$codecvt@_WDH@std@@MEBAHXZ",Kind::Wide,Op::Encoding,70,80,0},
    {"?do_in@?$codecvt@_WDH@std@@MBEHAAHPBD1AAPBDPA_W3AAPA_W@Z","?do_in@?$codecvt@_WDH@std@@MEBAHAEAHPEBD1AEAPEBDPEA_W3AEAPEA_W@Z",Kind::Wide,Op::In,70,90,7},
    {"??0?$codecvt@_WDH@std@@QAE@ABV_Locinfo@1@I@Z","??0?$codecvt@_WDH@std@@QEAA@AEBV_Locinfo@1@_K@Z",Kind::Wide,Op::Info,70,90,2},
    {"?_Init@?$codecvt@_WDH@std@@IAEXABV_Locinfo@2@@Z","?_Init@?$codecvt@_WDH@std@@IEAAXAEBV_Locinfo@2@@Z",Kind::Wide,Op::Init,70,90,1},
    {"?do_length@?$codecvt@_WDH@std@@MBEHABHPBD1I@Z","?do_length@?$codecvt@_WDH@std@@MEBAHAEBHPEBD1_K@Z",Kind::Wide,Op::Length,70,90,4},
    {"?do_max_length@?$codecvt@_WDH@std@@MBEHXZ","?do_max_length@?$codecvt@_WDH@std@@MEBAHXZ",Kind::Wide,Op::Max,70,90,0},
    {"?do_always_noconv@?$codecvt@_WDH@std@@MBE_NXZ","?do_always_noconv@?$codecvt@_WDH@std@@MEBA_NXZ",Kind::Wide,Op::Noconv,70,90,0},
    {"?do_out@?$codecvt@_WDH@std@@MBEHAAHPB_W1AAPB_WPAD3AAPAD@Z","?do_out@?$codecvt@_WDH@std@@MEBAHAEAHPEB_W1AEAPEB_WPEAD3AEAPEAD@Z",Kind::Wide,Op::Out,70,90,7},
    {"?do_unshift@?$codecvt@_WDH@std@@MBEHAAHPAD1AAPAD@Z","?do_unshift@?$codecvt@_WDH@std@@MEBAHAEAHPEAD1AEAPEAD@Z",Kind::Wide,Op::Unshift,70,90,4},
};
inline constexpr std::array<std::string_view,4> tables{"??_7codecvt_base@std@@6B@","??_7?$codecvt@DDH@std@@6B@",
    "??_7?$codecvt@GDH@std@@6B@","??_7?$codecvt@_WDH@std@@6B@"};
inline constexpr std::string_view deleters[4][2]{
    {"internal-msvcp-cvt-base32","internal-msvcp-cvt-base64"},{"internal-msvcp-cvt-char32","internal-msvcp-cvt-char64"},
    {"internal-msvcp-cvt-ushort32","internal-msvcp-cvt-ushort64"},{"internal-msvcp-cvt-wide32","internal-msvcp-cvt-wide64"}};
inline constexpr unsigned kind_count(unsigned ver){return ver==60?3:4;}
inline constexpr unsigned slots(unsigned ver,Kind k){return k==Kind::Base?4:ver==60?7:8;}
inline constexpr bool has_vector(unsigned ver,Kind k){return k==Kind::Wide || k==Kind::Ushort || (k==Kind::Char && ver<=70);}
template<class Memory> void construct_facet(const Memory& mem,typename Memory::Word self,unsigned p,
        typename Memory::Word table,typename Memory::Word references){
    mem.put_pointer(self,table);
    mem.put_pointer(self+p,references);
}
inline constexpr bool supports(const Entry& e,unsigned ver){return e.first<=ver && ver<=e.last;}
inline const Entry* find(unsigned ver,std::string_view n){
    if(ver<60 || ver>90 || !n.starts_with('?') || n.find("codecvt")==n.npos)return nullptr;
    for(const auto& e:entries)if(supports(e,ver) && (e.win32==n || e.win64==n))return &e;
    return nullptr;
}
inline int deleting(std::string_view family,bool win32){
    if(!family.starts_with("internal-msvcp-cvt-"))return -1;
    for(unsigned i=0;i<4;++i)if(family==deleters[i][!win32])return static_cast<int>(i);
    return -1;
}
inline constexpr std::string_view routine(Op op,unsigned ver){
    switch(op){
    case Op::Noconv:case Op::Encoding:return "cvt_wide_zero";
    case Op::Max:return "cvt_wide_max";
    case Op::In:return "cvt_wide_in";
    case Op::Out:return "cvt_wide_out";
    case Op::Length:return ver==60?"cvt_wide_length60":"cvt_wide_length";
    case Op::Unshift:return "cvt_wide_unshift";
    default:return {};
    }
}
}
