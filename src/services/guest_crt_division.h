#pragma once

typedef struct { int quotient, remainder; } CrtDiv32;
typedef struct { long long quotient, remainder; } CrtDiv64;

#ifdef __i386__
__declspec(dllimport) CrtDiv32 __cdecl div(int, int);
__declspec(dllimport) CrtDiv64 __cdecl lldiv(long long, long long);
#define CRT_DIV_SLOW32 div
#define CRT_DIV_SLOW64 lldiv
#define CRT_DIV_NAME(fn) guest_crt_##fn
#else
__declspec(dllexport) CrtDiv32 (*volatile host_div)(int, int);
__declspec(dllexport) CrtDiv64 (*volatile host_lldiv)(long long, long long);
#define CRT_DIV_SLOW32 host_div
#define CRT_DIV_SLOW64 host_lldiv
#define CRT_DIV_NAME(fn) guest_##fn
#endif

__declspec(dllexport) CrtDiv32 __cdecl CRT_DIV_NAME(div)(int numerator, int denominator) {
    if (!denominator || (numerator == (-2147483647 - 1) && denominator == -1))
        return CRT_DIV_SLOW32(numerator, denominator);
    CrtDiv32 result = {numerator / denominator, numerator % denominator};
    return result;
}

__declspec(dllexport) CrtDiv64 __cdecl CRT_DIV_NAME(lldiv)(long long numerator, long long denominator) {
#ifdef __i386__
    if (!denominator) return CRT_DIV_SLOW64(numerator, denominator);
    /* Win32 的 64 位元除法先求無號大小。最小負值除以 -1 時，
     * 商保留原位元，餘數為零，與雙字除法常式的結果相同。 */
    uint64_t remainder;
    uint64_t quotient = win32_divide_pair((uint64_t)numerator,(uint64_t)denominator,1,&remainder);
    CrtDiv64 result = {(long long)quotient, (long long)remainder};
#else
    if (!denominator || (numerator == (-9223372036854775807LL - 1) && denominator == -1))
        return CRT_DIV_SLOW64(numerator, denominator);
    CrtDiv64 result = {numerator / denominator, numerator % denominator};
#endif
    return result;
}
#undef CRT_DIV_NAME
#undef CRT_DIV_SLOW32
#undef CRT_DIV_SLOW64
