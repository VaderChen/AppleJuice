#pragma once
#include <stdint.h>

// MSVC Win32 編譯器 helper 只讀 CL。位移超過字寬時留下零或符號延伸。
static inline uint64_t win32_allshl(uint64_t value,uint8_t count) {
    return count<64 ? value<<count : 0;
}
static inline uint64_t win32_aullshr(uint64_t value,uint8_t count) {
    return count<64 ? value>>count : 0;
}
static inline uint64_t win32_allshr(uint64_t value,uint8_t count) {
    return count<64 ? (uint64_t)((int64_t)value>>count) : 0-(value>>63);
}

// 呼叫端提供無號除法與除零例外路徑。以無號大小計算，保留 INT64_MIN / -1 的 Win32 回繞。
static inline uint64_t win32_divide_pair(uint64_t a,uint64_t b,int signed_operands,uint64_t *remainder) {
    const int negative_a=signed_operands && (a>>63);
    const int negative_b=signed_operands && (b>>63);
    uint64_t quotient=WIN32_UNSIGNED_DIVIDE(negative_a?0-a:a,negative_b?0-b:b,remainder);
    if(negative_a)*remainder=0-*remainder;
    return negative_a!=negative_b ? 0-quotient : quotient;
}
