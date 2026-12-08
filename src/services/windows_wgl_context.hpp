#pragma once

#include "x64arm/windows_opengl_reset.hpp"
#include <array>
#include <bit>
#include <charconv>
#include <compare>
#include <cstdint>
#include <string_view>

namespace x64arm {

inline constexpr unsigned wgl_context_debug=1,wgl_context_forward=2,wgl_context_robust_access=4;
inline constexpr unsigned wgl_core_profile=1,wgl_compatibility_profile=2;
inline constexpr unsigned wgl_invalid_version=0x2095,wgl_invalid_profile=0x2096;
inline constexpr unsigned wgl_invalid_pixel_format=2000,wgl_invalid_parameter=87;
inline constexpr unsigned wgl_context_list_limit=64;

struct WglVersion {
    int major{},minor{};
    constexpr auto operator<=>(const WglVersion&)const=default;
};

struct WglContextRequest {
    WglVersion version{1,0};
    int layer{};
    unsigned flags{},profile{wgl_core_profile},reset_strategy{gl_no_reset_notification};
};

template<typename ReadWord>
unsigned wgl_read_context_request(WglContextRequest& request,ReadWord read){
    for(unsigned pair=0;pair<wgl_context_list_limit;++pair){
        const auto name=read(2*pair);
        if(!name)return 0;
        const auto value=read(2*pair+1);
        switch(name){
        case 0x2091:request.version.major=std::bit_cast<int>(value);break;
        case 0x2092:request.version.minor=std::bit_cast<int>(value);break;
        case 0x2093:request.layer=std::bit_cast<int>(value);break;
        case 0x2094:request.flags=value;break;
        case 0x9126:request.profile=value;break;
        case 0x8256:request.reset_strategy=value;break;
        default:return wgl_invalid_parameter;
        }
    }
    return wgl_invalid_parameter;
}

inline unsigned wgl_context_request_error(const WglContextRequest& request){
    constexpr std::array highest_minor{5,1,3,6};
    const auto [major,minor]=request.version;
    if(major<1 || major>static_cast<int>(highest_minor.size()) || minor<0 ||
       minor>highest_minor[static_cast<unsigned>(major-1)] ||
       (major<3 && (request.flags&wgl_context_forward)))return wgl_invalid_version;
    if(request.layer || (request.flags&~(wgl_context_debug|wgl_context_forward|wgl_context_robust_access)) ||
       (request.reset_strategy!=gl_no_reset_notification && request.reset_strategy!=gl_lose_context_on_reset))
        return wgl_invalid_parameter;
    if(request.version>=WglVersion{3,2} && request.profile!=wgl_core_profile &&
       request.profile!=wgl_compatibility_profile)return wgl_invalid_profile;
    return 0;
}

inline WglVersion wgl_reported_version(std::string_view display){
    if(display.empty())return {};
    const auto* end=display.data()+display.size();
    WglVersion version;
    const auto major=std::from_chars(display.data(),end,version.major);
    if(major.ec!=std::errc{} || major.ptr==end || *major.ptr!='.')return {};
    const auto minor=std::from_chars(major.ptr+1,end,version.minor);
    return minor.ec==std::errc{} && version.major>0 && version.minor>=0 ? version : WglVersion{};
}

inline unsigned wgl_context_version_error(const WglContextRequest& request,WglVersion supported){
    if(request.version>supported || (request.flags&wgl_context_forward))return wgl_invalid_version;
    // 目前的 drawable 只執行相容固定管線，還沒有移除舊功能的 core profile。
    if(request.version>=WglVersion{3,2} && request.profile!=wgl_compatibility_profile)return wgl_invalid_profile;
    return 0;
}

}
