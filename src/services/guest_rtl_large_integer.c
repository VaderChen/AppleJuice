#include <stdint.h>
#define RTL_ENTRY(T,name) __declspec(dllexport) T __stdcall guest_##name
#include "rtl_large_integer.h"

// 只有除數為零或窄商溢位時回到同一函式的宿主入口，以共用 Windows 例外派送。
__declspec(dllimport) uint32_t __stdcall RtlEnlargedUnsignedDivide(uint64_t,uint32_t,uint32_t*);
__declspec(dllimport) uint64_t __stdcall RtlExtendedLargeIntegerDivide(uint64_t,uint32_t,uint32_t*);
__declspec(dllimport) uint64_t __stdcall RtlLargeIntegerDivide(uint64_t,uint64_t,uint64_t*);

static inline uint32_t divide_words(uint32_t high,uint32_t low,uint32_t divisor,uint32_t *remainder) {
    uint32_t quotient, rest;
    __asm__("divl %4" : "=a"(quotient),"=d"(rest) : "0"(low),"1"(high),"rm"(divisor) : "cc");
    if(remainder)*remainder=rest;
    return quotient;
}

RTL_ENTRY(uint32_t,RtlEnlargedUnsignedDivide)(uint64_t a,uint32_t b,uint32_t *remainder) {
    if((a>>32)>=b)return RtlEnlargedUnsignedDivide(a,b,remainder);
    return divide_words((uint32_t)(a>>32),(uint32_t)a,b,remainder);
}

RTL_ENTRY(uint64_t,RtlExtendedLargeIntegerDivide)(uint64_t a,uint32_t b,uint32_t *remainder) {
    if(!b)return RtlExtendedLargeIntegerDivide(a,b,remainder);
    const uint32_t high=(uint32_t)(a>>32);
    const uint32_t upper=high/b;
    return ((uint64_t)upper<<32) | divide_words(high%b,(uint32_t)a,b,remainder);
}

RTL_ENTRY(uint64_t,RtlLargeIntegerDivide)(uint64_t a,uint64_t b,uint64_t *remainder) {
    if(!b)return RtlLargeIntegerDivide(a,b,remainder);
    uint64_t quotient=0;
    if(b<=UINT32_MAX){
        uint32_t rest;
        quotient=guest_RtlExtendedLargeIntegerDivide(a,(uint32_t)b,&rest);
        a=rest;
    }else if(a>=b){
        // 除數已超過 32 位元，對齊最高位後最多只需 32 次比較。
        unsigned shift=(unsigned)(__builtin_clz((uint32_t)(b>>32))-__builtin_clz((uint32_t)(a>>32)));
        uint64_t aligned=b<<shift;
        do{
            quotient<<=1;
            if(a>=aligned){a-=aligned;++quotient;}
            aligned>>=1;
        }while(shift--);
    }
    if(remainder)*remainder=a;
    return quotient;
}

#define WIN32_UNSIGNED_DIVIDE guest_RtlLargeIntegerDivide
#include "win32_integer_helpers.h"
#undef WIN32_UNSIGNED_DIVIDE
#include "guest_crt_division.h"

// i386 GCC regparm(3) 對 QWORD、BYTE 的參數配置正好是 EDX:EAX、CL，無堆疊參數。
#define REGISTER_SHIFT(name) \
    __declspec(dllexport) __attribute__((regparm(3))) uint64_t guest__##name(uint64_t value,uint8_t count) { \
        return win32_##name(value,count); \
    }
REGISTER_SHIFT(allshl)
REGISTER_SHIFT(allshr)
REGISTER_SHIFT(aullshr)
#undef REGISTER_SHIFT

RTL_ENTRY(uint64_t,_allmul)(uint64_t a,uint64_t b) {return a*b;}
RTL_ENTRY(uint64_t,_alldiv)(uint64_t a,uint64_t b) {
    uint64_t remainder;return win32_divide_pair(a,b,1,&remainder);
}
RTL_ENTRY(uint64_t,_aulldiv)(uint64_t a,uint64_t b) {
    uint64_t remainder;return guest_RtlLargeIntegerDivide(a,b,&remainder);
}
RTL_ENTRY(uint64_t,_allrem)(uint64_t a,uint64_t b) {
    uint64_t remainder;win32_divide_pair(a,b,1,&remainder);return remainder;
}
RTL_ENTRY(uint64_t,_aullrem)(uint64_t a,uint64_t b) {
    uint64_t remainder;guest_RtlLargeIntegerDivide(a,b,&remainder);return remainder;
}

static uint64_t __attribute__((used,noinline,cdecl)) signed_divide(uint64_t a,uint64_t b,uint64_t *remainder) {
    return win32_divide_pair(a,b,1,remainder);
}
// 兩個結果同時回傳：EDX:EAX 為商，EBX:ECX 為餘數；EBP、EDI、ESI 保留。
#define BOTH_RESULTS(name,call_target) \
    __declspec(dllexport) __attribute__((naked)) void guest__##name(void) { \
        __asm__("pushl %ebp\n movl %esp,%ebp\n subl $8,%esp\n leal -8(%ebp),%eax\n" \
                "pushl %eax\n pushl 20(%ebp)\n pushl 16(%ebp)\n pushl 12(%ebp)\n pushl 8(%ebp)\n" \
                "call " call_target "\n movl -8(%ebp),%ecx\n movl -4(%ebp),%ebx\n leave\n ret $16"); \
    }
BOTH_RESULTS(alldvrm,"_signed_divide")
BOTH_RESULTS(aulldvrm,"_guest_RtlLargeIntegerDivide@20")
#undef BOTH_RESULTS

