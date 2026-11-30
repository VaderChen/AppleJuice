#include "icu_binary_property_query.hpp"
#include <stddef.h>

namespace {
using namespace x64arm::icu_binary_property::data;
bool scalar_property(UChar32 c,UProperty property){
    if(static_cast<uint32_t>(property)>=UCHAR_BINARY_LIMIT)return false;
    size_t first=0,last=sizeof(property_ranges)/sizeof(property_ranges[0]);
    while(last-first>1){
        const size_t middle=first+(last-first)/2;
        if((property_ranges[middle]>>11)<=static_cast<uint32_t>(c))first=middle;
        else last=middle;
    }
    const size_t mask=property_ranges[first]&2047;
    const uint32_t word=property_masks[mask*((UCHAR_BINARY_LIMIT+31)/32)+static_cast<unsigned>(property)/32];
    return ((word>>(static_cast<unsigned>(property)%32))&1)!=0;
}
}

extern "C" UBool u_hasBinaryProperty(UChar32 code,UProperty property){
    if(static_cast<uint32_t>(property)>=UCHAR_BINARY_LIMIT)return false;
    if(static_cast<uint32_t>(code)>0x10ffff){
        // 超出 Unicode 的輸入保留原生 provider 對個別屬性的處理。
        return u_getIntPropertyValue(code,property)!=0;
    }
    return scalar_property(code,property);
}

extern "C" UBool u_stringHasBinaryProperty(const UChar* text,int32_t length,UProperty property){
    return x64arm::icu_binary_property::query(text!=nullptr,length,property,
        [&](int i){return text[i];},scalar_property);
}
