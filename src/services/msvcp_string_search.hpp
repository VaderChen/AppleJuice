#pragma once

namespace x64arm::msvcp_string_search {
enum class Mode { Find, RFind, FirstOf, LastOf, FirstNotOf, LastNotOf };

// 呼叫端提供碼元讀取，客體常式直接讀記憶體，宿主回退經 GuestMemory 驗證。
template<typename Size,typename ValueAt,typename NeedleAt>
inline Size locate(Mode mode,Size size,Size pos,Size count,ValueAt value,NeedleAt needle){
    constexpr Size missing=~Size{0};
    const bool reverse=mode==Mode::RFind || mode==Mode::LastOf || mode==Mode::LastNotOf;
    const bool substring=mode==Mode::Find || mode==Mode::RFind;
    const bool negate=mode==Mode::FirstNotOf || mode==Mode::LastNotOf;
    Size last;
    if(substring){
        if(count>size)return missing;
        last=size-count;
    }else{
        if(!size || (!count && !negate))return missing;
        last=size-1;
    }
    if(!reverse && pos>last)return missing;
    Size i=pos<last?pos:last;
    if(!count)return i;
    for(;;){
        if(substring){
            Size j=0;
            while(j<count && value(i+j)==needle(j))++j;
            if(j==count)return i;
        }else{
            const auto unit=value(i);
            Size j=0;
            while(j<count && unit!=needle(j))++j;
            if((j<count)!=negate)return i;
        }
        if(reverse){
            if(!i)return missing;
            --i;
        }else{
            if(i==last)return missing;
            ++i;
        }
    }
}
}
