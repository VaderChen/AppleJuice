#pragma once

#include "x64arm/glsl.hpp"
#include <algorithm>
#include <charconv>
#include <optional>
#include <string_view>
#include <utility>

namespace x64arm {
using GlVaryingSlot=std::pair<unsigned,unsigned>;
using GlVaryingRemap=std::map<GlVaryingSlot,GlVaryingSlot>;

inline std::optional<GlVaryingRemap> gl_varying_remap(std::span<const GlslVarying> outputs,std::span<const GlslVarying> inputs){
    GlVaryingRemap remap;
    for(const auto& input:inputs){
        const auto match=std::ranges::find_if(outputs,[&](const auto& output){
            if(output.scalar_type!=input.scalar_type || output.width!=input.width ||
               output.components!=input.components || output.component!=input.component)return false;
            if(output.explicit_location && input.explicit_location)return output.location==input.location;
            return output.name==input.name;
        });
        if(match==outputs.end())return std::nullopt;
        const GlVaryingSlot source{input.location,input.component},destination{match->location,match->component};
        if(source!=destination){
            if(!remap.emplace(source,destination).second)return std::nullopt;
            if(input.width==64 && input.components>2 &&
               !remap.emplace(GlVaryingSlot{source.first+1,0},GlVaryingSlot{destination.first+1,0}).second)return std::nullopt;
        }
    }
    return remap;
}

inline std::string gl_remap_metal_varyings(std::string_view source,const GlVaryingRemap& remap){
    constexpr std::string_view prefix="[[user(locn";
    std::string result;
    result.reserve(source.size());
    while(!source.empty()){
        const auto start=source.find(prefix);
        if(start==std::string_view::npos){result.append(source);break;}
        result.append(source.substr(0,start+prefix.size()));
        source.remove_prefix(start+prefix.size());
        const auto end=source.find(')');
        if(end==std::string_view::npos){result.append(source);break;}
        const auto tag=source.substr(0,end);
        const auto* limit=tag.data()+tag.size();
        GlVaryingSlot slot{};
        auto parsed=std::from_chars(tag.data(),limit,slot.first);
        if(parsed.ec==std::errc{} && parsed.ptr!=limit && *parsed.ptr=='_')
            parsed=std::from_chars(parsed.ptr+1,limit,slot.second);
        const auto found=parsed.ec==std::errc{} && parsed.ptr==limit?remap.find(slot):remap.end();
        if(found==remap.end())result.append(tag);
        else{
            result+=std::to_string(found->second.first);
            if(found->second.second)result+="_"+std::to_string(found->second.second);
        }
        source.remove_prefix(end);
    }
    return result;
}
}
