#pragma once
#include "x64arm/monitor_control.hpp"
#include <bitset>
#include <charconv>
#include <string_view>

namespace x64arm::mccs {
using ddcci::Byte;
using ddcci::Channel;
using ddcci::Feature;
using ddcci::Status;
constexpr unsigned malformed=15200,invalid_version=15201,invalid_value=15202,version_mismatch=15203;
constexpr unsigned invalid_technology=15206,unsupported_temperature=15207;

struct Profile {
    std::bitset<256> features,commands,presets;
    unsigned version{};
    bool command_list{},preset_list{};
};

inline void skip_space(std::string_view& s){
    s.remove_prefix(std::min(s.size(),s.find_first_not_of(" \t\n\r")));
}
// 只取目前層的群組。廠商欄位或視窗設定可再包含任意深度的括號。
inline bool group(std::string_view& input,std::string_view& body){
    if(!input.starts_with('('))return false;
    unsigned depth=1;
    for(std::size_t i=1;i<input.size();++i){
        if(input[i]=='(')++depth;
        else if(input[i]==')' && --depth==0){
            body=input.substr(1,i-1);
            input.remove_prefix(i+1);
            return true;
        }
    }
    return false;
}
inline bool hex_byte(std::string_view& s,unsigned& value){
    if(s.size()<2)return false;
    auto digits=s.substr(0,2);
    const auto [end,error]=std::from_chars(digits.data(),digits.data()+2,value,16);
    if(error!=std::errc{} || end!=digits.data()+2)return false;
    s.remove_prefix(2);return true;
}
inline bool byte_list(std::string_view s,std::bitset<256>& result){
    skip_space(s);
    while(!s.empty()){
        unsigned value;if(!hex_byte(s,value))return false;
        result.set(value);skip_space(s);
    }
    return true;
}
inline bool feature_list(std::string_view s,Profile& profile){
    skip_space(s);
    while(!s.empty()){
        unsigned code;if(!hex_byte(s,code))return false;
        profile.features.set(code);skip_space(s);
        if(s.starts_with('(')){
            std::string_view values;
            if(!group(s,values))return false;
            if(code==0x14){
                profile.preset_list=true;
                if(!byte_list(values,profile.presets))return false;
            }
            skip_space(s);
        }
    }
    return true;
}
inline bool same_name(std::string_view name,std::string_view lower){
    return name.size()==lower.size() && std::equal(name.begin(),name.end(),lower.begin(),
        [](char a,char b){return (a>='A' && a<='Z'?a-'A'+'a':a)==b;});
}
inline unsigned parse_profile(std::string_view s,Profile& profile){
    skip_space(s);
    if(s.starts_with('(')){
        std::string_view inner;
        if(!group(s,inner))return malformed;
        skip_space(s);if(!s.empty())return malformed;s=inner;
    }
    skip_space(s);
    if(s.empty())return malformed;
    while(!s.empty()){
        const auto n=s.find_first_of("( \t\n\r)");
        if(!n || n==s.npos)return malformed;
        const auto name=s.substr(0,n);s.remove_prefix(n);skip_space(s);
        std::string_view data;
        if(!group(s,data))return malformed;
        if(same_name(name,"vcp")){
            if(!feature_list(data,profile))return malformed;
        }else if(same_name(name,"cmds")){
            profile.command_list=true;
            if(!byte_list(data,profile.commands))return malformed;
        }else if(same_name(name,"mccs_ver")){
            skip_space(data);
            const auto last=data.find_last_not_of(" \t\n\r");
            if(last==data.npos)return invalid_version;
            data=data.substr(0,last+1);
            const auto end=data.data()+data.size();
            unsigned major=0,minor=0;
            const auto first=std::from_chars(data.data(),end,major);
            if(first.ec!=std::errc{} || first.ptr==end || *first.ptr!='.')return invalid_version;
            const auto second=std::from_chars(first.ptr+1,end,minor);
            if(second.ec!=std::errc{} || second.ptr!=end || !major || major>255 || minor>255)return invalid_version;
            profile.version=(major<<8)|minor;
        }
        skip_space(s);
    }
    return 0;
}
inline unsigned read_profile(Channel& channel,Profile& profile){
    std::string text;
    const auto status=ddcci::capabilities(channel,text);
    if(status!=Status::ok)return ddcci::windows_error(status);
    if(const auto error=parse_profile(text,profile))return error;
    if(profile.features[0xdf]){
        Feature value;
        const auto result=ddcci::get_feature(channel,0xdf,value);
        if(result!=Status::ok)return ddcci::windows_error(result);
        if(!(value.current>>8))return invalid_version;
        if(profile.version && value.current!=profile.version)return version_mismatch;
        profile.version=value.current;
    }
    return 0;
}

constexpr std::array<unsigned,8> kelvin{4000,5000,6500,7500,8200,9300,10000,11500};
struct Temperature {
    unsigned current{},mask{},fixed{},step{},max_steps{};
};
inline unsigned read_temperature(Channel& channel,const Profile& profile,Temperature& result){
    bool allow_steps=profile.features[0x0b] && profile.features[0x0c];
    if(profile.features[0x14]){
        Feature preset;
        const auto status=ddcci::get_feature(channel,0x14,preset);
        if(status!=Status::ok)return ddcci::windows_error(status);
        const unsigned code=preset.current&255;
        // 2.2、3.0 的 MH 為精度。零表示僅能調整冷暖，沒有對應的絕對色溫。
        const unsigned tolerance=preset.maximum>>8;
        const bool absolute=profile.version<0x202 || (tolerance>=1 && tolerance<=10);
        if(absolute){
            for(unsigned i=0;i<kelvin.size();++i)
                if(profile.presets[i+3] || (!profile.preset_list && code==i+3))result.fixed|=1u<<i;
            if(code>=3 && code<=10)result.current=code-2;
        }
        if(profile.version>=0x202 && profile.version!=0x300)
            allow_steps=allow_steps && code>=0x0b && code<=0x0d;
    }
    result.mask=result.fixed;
    if(allow_steps){
        Feature increment,range;
        auto status=ddcci::get_feature(channel,0x0b,increment);
        if(status==Status::ok)status=ddcci::get_feature(channel,0x0c,range);
        if(status!=Status::ok)return result.mask?0:ddcci::windows_error(status);
        if(!increment.current || increment.current>5000 || range.current>range.maximum)
            return result.mask?0:invalid_value;
        result.step=increment.current;result.max_steps=range.maximum;
        for(unsigned i=0;i<kelvin.size();++i){
            const auto delta=kelvin[i]-3000;
            if(delta%result.step || delta/result.step>result.max_steps)continue;
            result.mask|=1u<<i;
            if(!result.current && delta/result.step==range.current)result.current=i+1;
        }
    }
    return 0;
}
}
