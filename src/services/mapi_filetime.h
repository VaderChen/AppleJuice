#pragma once
#include <stdint.h>

static inline uint64_t mapi_add_filetime(uint64_t left,uint64_t right,uint16_t *carry){
    const uint64_t sum=left+right;
    if(!carry)return sum;
    const uint64_t result=sum+(*carry!=0);
    *carry=(uint16_t)(sum<left || result<sum);
    return result;
}
