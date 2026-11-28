#pragma once

namespace x64arm::msvcp_string_compare {
template<typename Size,typename Left,typename Right>
inline int order(Size left_size,Size right_size,Left left,Right right){
    const auto count=left_size<right_size?left_size:right_size;
    for(Size i=0;i<count;++i){
        const auto a=left(i),b=right(i);
        if(a!=b)return a<b?-1:1;
    }
    return left_size<right_size?-1:left_size>right_size;
}
}
