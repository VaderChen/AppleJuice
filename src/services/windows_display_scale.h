#pragma once
#include <stdint.h>

/* 桌面 DC 的邏輯 DPI。ATL 的常駐常式與 GetDeviceCaps 使用同一個來源。 */
enum { windows_display_dpi_x=96, windows_display_dpi_y=96, windows_himetric_per_inch=2540 };

/* Win32 MulDiv。保留宿主對溢位／零除的完整返回值，正常值以低 32 位元傳回。 */
static inline uint64_t windows_mul_div(int32_t a,int32_t b,int32_t divisor){
    if(!divisor)return UINT64_MAX;
    int64_t product=(int64_t)a*b;
    uint32_t denominator=divisor<0?0u-(uint32_t)divisor:(uint32_t)divisor;
    uint64_t rounded=(uint64_t)(product<0?-product:product)+denominator/2;
    uint32_t quotient;
#if defined(__i386__)
    /* 32 位元客體無外部執行階段；先排除商超出 EAX 的情形再執行 divl。 */
    uint32_t high=(uint32_t)(rounded>>32);
    if(high>=denominator)return UINT64_MAX;
    __asm__("divl %2" : "=a"(quotient), "+d"(high) : "rm"(denominator), "0"((uint32_t)rounded) : "cc");
#else
    uint64_t magnitude=rounded/denominator;
    if(magnitude>UINT32_MAX)return UINT64_MAX;
    quotient=(uint32_t)magnitude;
#endif
    int negative=(product<0)!=(divisor<0);
    if(quotient>(uint32_t)INT32_MAX+(uint32_t)negative)return UINT64_MAX;
    return negative?0u-quotient:quotient;
}
static inline uint32_t windows_himetric_scale(int32_t value,int32_t dpi,int to_pixels){
    return (uint32_t)windows_mul_div(value,to_pixels?dpi:windows_himetric_per_inch,
                                     to_pixels?windows_himetric_per_inch:dpi);
}
