#pragma once
#include "msvcp_streambuf_cursor.hpp"
#include <array>
#include <string_view>

namespace x64arm::msvcp_cvt_links {
inline constexpr std::string_view lookup="internal-msvcp-filebuf-codecvt-lookup";
inline constexpr std::array<std::string_view,5> owners{"msvcp60.dll","msvcp70.dll","msvcp71.dll","msvcp80.dll","msvcp90.dll"};
struct Entry {std::string_view x86,x64;};
#define CVT_FILEBUF(T) {"?_Initcvt@?$basic_filebuf@" T "U?$char_traits@" T "@std@@@std@@IAEXPAV?$codecvt@" T "DH@2@@Z", \
                         "?_Initcvt@?$basic_filebuf@" T "U?$char_traits@" T "@std@@@std@@IEAAXPEAV?$codecvt@" T "DH@2@@Z"}
inline constexpr Entry files[]{CVT_FILEBUF("D"),CVT_FILEBUF("G"),CVT_FILEBUF("_W")};
#undef CVT_FILEBUF
#define FILE_LOCALE(sym,t,x,y) {"?" sym "@?$basic_filebuf@" t "U?$char_traits@" t "@std@@@std@@" x, \
                                 "?" sym "@?$basic_filebuf@" t "U?$char_traits@" t "@std@@@std@@" y}
inline constexpr Entry embedded[]{
    FILE_LOCALE("_Initcvt","D","IAEXXZ","IEAAXXZ"),FILE_LOCALE("_Initcvt","G","IAEXXZ","IEAAXXZ")};
#define FILE_IMBUE(t) FILE_LOCALE("imbue",t,"MAEXABVlocale@2@@Z","MEAAXAEBVlocale@2@@Z")
inline constexpr Entry imbue[]{FILE_IMBUE("D"),FILE_IMBUE("G"),FILE_IMBUE("_W")};
#undef FILE_IMBUE
#undef FILE_LOCALE
inline int locale_kind(unsigned ver,std::string_view name){
    if(ver<60 || ver>90 || !(name.starts_with("?imbue@?$basic_filebuf@") || name.starts_with("?_Initcvt@?$basic_filebuf@")))return -1;
    for(unsigned k=0;k<(ver==60?2U:3U);++k){
        const auto& e=ver==60?embedded[k]:imbue[k];
        if(name==e.x86 || name==e.x64)return static_cast<int>(k);
    }
    return -1;
}
#define CVT_ID(T) {"?_Id_func@?$codecvt@" T "DH@std@@SAAAVid@locale@2@XZ","?_Id_func@?$codecvt@" T "DH@std@@SAAEAVid@locale@2@XZ"}
inline constexpr Entry ids[]{CVT_ID("G"),CVT_ID("_W")};
#undef CVT_ID
inline constexpr std::array<std::string_view,2> cells{
    "?id@?$codecvt@GDH@std@@2V0locale@2@A","?id@?$codecvt@_WDH@std@@2V0locale@2@A"};
inline constexpr std::array<std::string_view,4> routines{"cvt_id80g","cvt_id80w","cvt_id90g","cvt_id90w"};
inline int id(unsigned ver,std::string_view symbol){
    if((ver!=80 && ver!=90) || !symbol.starts_with("?_Id_func@?$codecvt@"))return -1;
    for(unsigned i=0;i<2;++i)if(ids[i].x86==symbol || ids[i].x64==symbol)return static_cast<int>(i);
    return -1;
}
inline const Entry* file(unsigned ver,std::string_view symbol){
    if(ver<70 || ver>90 || !symbol.starts_with("?_Initcvt@?$basic_filebuf@"))return nullptr;
    for(const auto& e:files)if(e.x86==symbol || e.x64==symbol)return &e;
    return nullptr;
}
}
