#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <string_view>

namespace x64arm {class GuestMemory;struct Msvcp100State;}
namespace x64arm::msvcp_standard_outputs {
void copy_initial(const Msvcp100State&,const GuestMemory&,unsigned version,std::span<std::uint8_t> page);
struct Stream {
    std::string_view object, pointer32, pointer64, getter32, getter64;
    unsigned descriptor,kind;
    bool unitbuf;
    constexpr std::string_view getter(bool win32) const {return win32?getter32:getter64;}
    constexpr bool input() const {return descriptor==0;}
    constexpr std::string_view pointer(bool win32) const {return win32?pointer32:pointer64;}
};
#define STD_STREAM(name,cap,stream,unit,fd,kind,flush) Stream{ \
    "?" #name "@std@@3V?$basic_" #stream "@" unit "U?$char_traits@" unit "@std@@@1@A", \
    "?_Ptr_" #name "@std@@3PAV?$basic_" #stream "@" unit "U?$char_traits@" unit "@std@@@1@A", \
    "?_Ptr_" #name "@std@@3PEAV?$basic_" #stream "@" unit "U?$char_traits@" unit "@std@@@1@EA", \
    "?_" #cap "_func@std@@YAAAV?$basic_" #stream "@" unit "U?$char_traits@" unit "@std@@@1@XZ", \
    "?_" #cap "_func@std@@YAAEAV?$basic_" #stream "@" unit "U?$char_traits@" unit "@std@@@1@XZ",fd,kind,flush}
#define STD_FAMILY(prefix,cap,unit,kind) \
    STD_STREAM(prefix##cout,cap##out,ostream,unit,1,kind,false),STD_STREAM(prefix##cerr,cap##err,ostream,unit,2,kind,true), \
    STD_STREAM(prefix##clog,cap##log,ostream,unit,2,kind,false),STD_STREAM(prefix##cin,cap##in,istream,unit,0,kind,false)
inline constexpr std::array outputs{STD_FAMILY(,C,"D",0),STD_FAMILY(w,Wc,"G",1),STD_FAMILY(w,Wc,"_W",2)};
#undef STD_FAMILY
#undef STD_STREAM
inline constexpr std::string_view sync_flag="?_Sync@ios_base@std@@0_NA";
inline constexpr std::string_view sync_exchange="?sync_with_stdio@ios_base@std@@SA_N_N@Z";
constexpr std::string_view sync_getter(bool win32){
    return win32?"?_Sync_func@ios_base@std@@CAAA_NXZ":"?_Sync_func@ios_base@std@@CAAEA_NXZ";
}
inline constexpr std::string_view wide_count="?_Init_cnt@_Winit@std@@0HA";
inline constexpr std::string_view ushort_count="?_Init_cnt@_UShinit@std@@0HA";
constexpr const Stream& at(unsigned kind,unsigned index){return outputs[kind*4+index];}
inline constexpr std::array<std::string_view,9> modules{"msvcp60.dll","msvcp70.dll","msvcp71.dll","msvcp80.dll",
    "msvcp90.dll","msvcp100.dll","msvcp110.dll","msvcp120.dll","msvcp140.dll"};
constexpr std::span<const Stream> streams(std::string_view module,bool win32){
    if(module=="msvcp60.dll")return std::span(outputs).first(8);
    if(module=="msvcp70.dll" || module=="msvcp71.dll")return win32?std::span<const Stream>(outputs):std::span<const Stream>{};
    if(module=="msvcp80.dll" || module=="msvcp90.dll")return outputs;
    if(module=="msvcp100.dll" || module=="msvcp110.dll" || module=="msvcp120.dll" || module=="msvcp140.dll")return outputs;
    return {};
}
constexpr bool has_getters(std::string_view module){return module=="msvcp80.dll" || module=="msvcp90.dll";}
constexpr const Stream* getter(std::string_view module,std::string_view symbol,bool win32){
    if(has_getters(module) && symbol.find("_func@std@@")!=symbol.npos)
        for(const auto& stream:outputs)if(stream.getter(win32)==symbol)return &stream;
    return nullptr;
}
// 客體 DLL 的可寫頁，物件各自保留對齊空間；指標格沿用模組既有配置器。
inline constexpr unsigned objects_offset=1024,object_stride=128;
static_assert(objects_offset+outputs.size()*object_stride<=4096);
constexpr unsigned object_offset(unsigned i){return objects_offset+i*object_stride;}
}
