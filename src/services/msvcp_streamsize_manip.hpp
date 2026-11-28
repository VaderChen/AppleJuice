#pragma once
#include "msvcp_ios_access.hpp"
#include <array>
#include <string_view>

namespace x64arm::msvcp_streamsize_manip {
struct Format {
    unsigned version;
    std::array<std::string_view,2> make,apply32,apply64;
    std::array<std::string_view,3> flag_make;
};
inline constexpr Format formats[]{
    {60,{"guest_width60","guest_precision60"},{"Width60_32","Precision60_32"},{"Width60_64","Precision60_64"},{"guest_setbase60","guest_setflags60","guest_resetflags60"}},
    {90,{"guest_width90","guest_precision90"},{"Width90_32","Precision90_32"},{"Width90_64","Precision90_64"},{"guest_setbase90","guest_setflags90","guest_resetflags90"}},
    {100,{"guest_width100","guest_precision100"},{"Width100_32","Precision100_32"},{"Width100_64","Precision100_64"},{"guest_setbase100","guest_setflags100","guest_resetflags100"}}
};
inline constexpr std::array<std::string_view,2> int_names{
    "?setw@std@@YA?AU?$_Smanip@H@1@H@Z","?setprecision@std@@YA?AU?$_Smanip@H@1@H@Z"};
inline constexpr std::array<std::string_view,2> long_names{
    "?setw@std@@YA?AU?$_Smanip@_J@1@_J@Z","?setprecision@std@@YA?AU?$_Smanip@_J@1@_J@Z"};
inline constexpr std::array<std::string_view,3> flag_names{
    "?setbase@std@@YA?AU?$_Smanip@H@1@H@Z","?setiosflags@std@@YA?AU?$_Smanip@H@1@H@Z",
    "?resetiosflags@std@@YA?AU?$_Smanip@H@1@H@Z"};
inline constexpr unsigned flag_index(std::string_view symbol){
    for(unsigned i=0;i<flag_names.size();++i)if(symbol==flag_names[i])return i;
    return flag_names.size();
}
inline constexpr bool matches(std::string_view symbol){
    return symbol==int_names[0] || symbol==int_names[1] || symbol==long_names[0] || symbol==long_names[1] || flag_index(symbol)<flag_names.size();
}
inline constexpr unsigned operation(std::string_view symbol){return symbol.starts_with("?setprecision@")?1U:0U;}
inline constexpr const Format& format(unsigned version){return formats[version<71?0:version<100?1:2];}
inline constexpr std::string_view routine(unsigned version,std::string_view symbol){
    const auto& profile=format(version);
    const auto index=flag_index(symbol);
    return index<flag_names.size()?profile.flag_make[index]:profile.make[operation(symbol)];
}
inline constexpr bool accepts(unsigned version,bool x86,std::string_view symbol){
    if(!version || (!x86 && (version==70 || version==71)))return false;
    if(flag_index(symbol)<flag_names.size())return true;
    return (x86 && version<100?int_names:long_names)[operation(symbol)]==symbol;
}
}
