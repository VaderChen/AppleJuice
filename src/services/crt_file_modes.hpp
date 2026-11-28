#pragma once
#include <string_view>

namespace x64arm::crt_file_modes {
inline constexpr std::string_view legacy[]{"msvcrt.dll","msvcrtd.dll","msvcr70.dll","msvcr71.dll"};
inline constexpr std::string_view debug="msvcrtd.dll";
inline constexpr std::string_view debug_opens[]{
    "_fdopen","_wfdopen","_fsopen","_wfsopen","fopen","_wfopen","freopen","_wfreopen",
    "_open","_wopen","_sopen","_wsopen","_creat","_wcreat"
};
inline constexpr std::string_view query_cell(std::string_view query){
    if(query=="__p__fileinfo")return "_fileinfo";
    if(query=="__p__fmode")return "_fmode";
    if(query=="__p__commode")return "_commode";
    return {};
}
}
