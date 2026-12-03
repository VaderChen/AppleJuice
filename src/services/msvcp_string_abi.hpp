#pragma once

// 同一個修飾名用於模組的唯讀匯出及常駐 PE 的資料匯入。
#define X64ARM_MSVC_STRING_CLASS(unit) "?$basic_string@" unit "U?$char_traits@" unit "@std@@V?$allocator@" unit "@2@@std@@"
#define X64ARM_VC6_EMPTY_STORAGE(unit, ptr) "?_C@?1??_Nullstr@" X64ARM_MSVC_STRING_CLASS(unit) "CA" ptr unit "XZ@4" unit "B"

namespace x64arm::msvcp_string_abi {
inline constexpr const char invalid_argument[]="?_Xinvarg@_String_base@std@@SAXXZ";
struct Specialization {const char* code;unsigned width;const char* class_name;};
inline constexpr Specialization types[]{
    {"D",1,X64ARM_MSVC_STRING_CLASS("D")},
    {"_W",2,X64ARM_MSVC_STRING_CLASS("_W")},
    {"G",2,X64ARM_MSVC_STRING_CLASS("G")}
};
constexpr const char* empty_storage(unsigned width,bool x86){
    if(width==1)return x86?X64ARM_VC6_EMPTY_STORAGE("D","PB"):X64ARM_VC6_EMPTY_STORAGE("D","PEB");
    return x86?X64ARM_VC6_EMPTY_STORAGE("G","PB"):X64ARM_VC6_EMPTY_STORAGE("G","PEB");
}
template<typename Size> constexpr Size maximum(Size largest,unsigned width,bool shared){
    // VC6 的共用計數與結尾字元各佔一格。短字串版僅保留結尾字元。
    return largest/width-(shared?2:1);
}
template<typename Size> constexpr Size distance(Size end,Size begin,unsigned width){
    if(!end)return 0;
    return end>=begin?(end-begin)/width:Size{0}-(begin-end)/width;
}
}
