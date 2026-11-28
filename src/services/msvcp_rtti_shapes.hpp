#pragma once
#include "msvc_rtti_storage.hpp"
#include "msvcp_iostream_vbtables.hpp"
#include <string>

namespace x64arm::msvcp_detail {
inline std::string typed_stream(std::string_view kind,std::string_view unit){const std::string character(unit);return ".?AV?$basic_"+std::string(kind)+"@"+character+"U?$char_traits@"+character+"@std@@@std@@";}
inline std::string stream_type(std::string_view kind,bool wide){return typed_stream(kind,wide?"_W":"D");}
inline msvc_rtti::Shape facet_shape(std::string root,unsigned p,std::string middle={}){
    msvc_rtti::Shape result;result.flags=1;
    if(root!=".?AVfacet@locale@std@@")result.bases.push_back({std::move(root),static_cast<std::uint32_t>(middle.empty()?3:4)});
    if(!middle.empty())result.bases.push_back({std::move(middle),3});
    result.bases.push_back({".?AVfacet@locale@std@@",2});result.bases.push_back({".?AV_Facet_base@std@@",0});result.bases.push_back({".?AU_Crt_new_delete@std@@",0,static_cast<std::int32_t>(p)});return result;
}
inline msvc_rtti::Shape typed_stream_shape(std::string_view kind,std::string_view unit,unsigned p,unsigned version){
    msvc_rtti::Shape result;const auto ios=typed_stream("ios",unit);
    const unsigned chain=version==60?2U:3U;
    const auto bases=[&](bool virtual_base){result.bases.push_back({ios,chain-1,0,virtual_base?0:-1,virtual_base?4:0,virtual_base?80U:64U});
        result.bases.push_back({".?AVios_base@std@@",chain-2,0,virtual_base?0:-1,virtual_base?4:0});if(version!=60)result.bases.push_back({".?AV?$_Iosb@H@std@@",0,static_cast<std::int32_t>(p),virtual_base?0:-1,virtual_base?4:0});};
    if(kind=="streambuf"){result.bases.push_back({typed_stream(kind,unit),0});return result;}
    if(kind=="ios"){bases(false);return result;}
    if(kind=="ios_base"){
        result.bases.push_back({".?AVios_base@std@@",chain-2});
        if(version!=60)result.bases.push_back({".?AV?$_Iosb@H@std@@",0,static_cast<std::int32_t>(p)});
        return result;
    }
    result.constructor_displacement=version>=110?4U:0U;
    using msvcp_iostream::Owner;
    if(kind=="iostream"){
        result.flags=3;result.offset=msvcp_iostream::ios_offset(Owner::Both,version,p);result.bases.push_back({typed_stream(kind,unit),2*(chain+1)});result.bases.push_back({typed_stream("istream",unit),chain});bases(true);
        result.bases.push_back({typed_stream("ostream",unit),chain,static_cast<std::int32_t>(msvcp_iostream::input_size(version,p))});bases(true);
    }else{result.offset=msvcp_iostream::ios_offset(kind=="ostream"?Owner::Output:Owner::Input,version,p);result.bases.push_back({typed_stream(kind,unit),chain});bases(true);}
    return result;
}
inline msvc_rtti::Shape stream_shape(std::string_view kind,bool wide,unsigned p){
    return typed_stream_shape(kind,wide?"_W":"D",p,140);
}
}
