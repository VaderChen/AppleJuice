#pragma once

namespace x64arm::msvcp_detail {
struct IntegerConversion {unsigned long long bits;bool failed;};

// 呼叫端決定 Windows 目標寬度；宿主與常駐客體共用相同的上下限及無號負值規則。
inline constexpr IntegerConversion convert_integer(unsigned long long magnitude,bool negative,bool overflow,
                                                    unsigned width,bool signed_value,bool boolean=false){
    if(signed_value){
        const auto minimum_magnitude=1ULL<<(width-1),maximum=minimum_magnitude-1;
        const bool over=overflow || magnitude>(negative?minimum_magnitude:maximum);
        const auto clamped=over?(negative?minimum_magnitude:maximum):magnitude;
        const auto bits=negative?0ULL-clamped:clamped;
        if(boolean)return {bits!=0,over || bits>1};
        return {bits,over};
    }
    const auto maximum=width==64?~0ULL:(1ULL<<width)-1;
    if(overflow || magnitude>maximum)return {maximum,true};
    return {(negative?0ULL-magnitude:magnitude)&maximum,false};
}
}
