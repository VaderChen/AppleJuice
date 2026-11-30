#pragma once
#include <unicode/uchar.h>

namespace x64arm::icu_binary_property {
namespace data {
#include "guest_icu_binary_properties_data.inc"
}

template<class Read>
bool sequence_property(Read read,int32_t length,UProperty property){
    using namespace data;
    auto node=string_root;
    for(int32_t i=0;length<0 || i<length;++i){
        const uint16_t unit=read(i);
        if(length<0 && !unit)break;
        auto first=edge_offsets[node],last=edge_offsets[node+1];
        const auto limit=last;
        while(first<last){
            const auto middle=static_cast<uint16_t>(first+(last-first)/2);
            if(edge_labels[middle]<unit)first=middle+1;
            else last=middle;
        }
        if(first==limit || edge_labels[first]!=unit)return false;
        node=edge_targets[first];
    }
    return ((terminal_masks[node]>>(property-UCHAR_BASIC_EMOJI))&1)!=0;
}

// 保留單一碼點（含未成對代理碼元）與真正字串的 ICU 語義。
// 明確長度的 U+0000 是有效碼點，負長度則由結尾的零決定。
template<class Read,class Scalar>
bool query(bool present,int32_t length,UProperty property,Read read,Scalar scalar){
    if(!present || length==0)return false;
    if(length<=2){
        const auto first=read(0);
        if(length==1)return scalar(first,property);
        if(length<0 && !first)return false;
        const bool lead=first>=0xd800 && first<=0xdbff;
        if(length<0 || lead){
            const auto second=read(1);
            if(length<0 && !second)return scalar(first,property);
            if(lead && second>=0xdc00 && second<=0xdfff && (length==2 || !read(2)))
                return scalar(0x10000+((first-0xd800)<<10)+(second-0xdc00),property);
        }
    }
    return property>=UCHAR_BASIC_EMOJI && property<=UCHAR_RGI_EMOJI && sequence_property(read,length,property);
}
}
