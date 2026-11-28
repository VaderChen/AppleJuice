#pragma once
/* 延伸精度格式可涵蓋兩個 binary64 值的乘積及商；以目的精度運算，只將指數
   回捲後才寫入 binary32／binary64，避免由 Infinity 或已捨入的零回推。 */
static IeeeBits scaled_proposal(unsigned op, unsigned input_bytes, unsigned result_bytes,
                                IeeeBits first, IeeeBits second, unsigned csr, int overflow,
                                unsigned *status) {
    unsigned short cw=(unsigned short)(0x7fu | (result_bytes==8 ? 0x200u : 0u) |
                                      (((csr>>13)&3u)<<10));
    int scale=(result_bytes==4 ? 192 : 1536)*(overflow ? -1 : 1);
    if (op==8) first=second;
    if (csr&0x40u) {
        IeeeBits exp=input_bytes==4 ? 0x7f800000ULL : 0x7ff0000000000000ULL;
        IeeeBits sign=input_bytes==4 ? 0x80000000ULL : 0x8000000000000000ULL;
        if (!(first&exp)) first&=sign;
        if (!(second&exp)) second&=sign;
    }
    _Alignas(16) unsigned char saved[512];
    IeeeBits result=0;
    unsigned short sw;
#ifdef _WIN64
#define SAVE_IEEE_XSTATE "fxsave64"
#define RESTORE_IEEE_XSTATE "fxrstor64"
#else
#define SAVE_IEEE_XSTATE "fxsave"
#define RESTORE_IEEE_XSTATE "fxrstor"
#endif
#define SCALED_REAL(suffix) __asm__ volatile( \
    SAVE_IEEE_XSTATE " %[saved]; fninit; fldcw %[cw]; fildl %[scale]; fld" suffix " %[first];" \
    "cmpl $1,%[op]; jne 1f; fadd" suffix " %[second]; jmp 4f;" \
    "1: cmpl $2,%[op]; jne 2f; fsub" suffix " %[second]; jmp 4f;" \
    "2: cmpl $3,%[op]; jne 3f; fmul" suffix " %[second]; jmp 4f;" \
    "3: cmpl $4,%[op]; jne 4f; fdiv" suffix " %[second];" \
    "4: fscale; cmpl $4,%[size]; jne 5f; fstps %[out]; jmp 6f;" \
    "5: fstpl %[out]; 6: fnstsw %[sw]; " RESTORE_IEEE_XSTATE " %[saved]" \
    : [saved] "=&m"(saved),[out] "+m"(result),[sw] "=m"(sw) \
    : [cw] "m"(cw),[scale] "m"(scale),[op] "r"(op),[size] "r"(result_bytes), \
      [first] "m"(first),[second] "m"(second) : "cc","memory")
    if(input_bytes==4) { SCALED_REAL("s"); } else { SCALED_REAL("l"); }
#undef SCALED_REAL
#undef RESTORE_IEEE_XSTATE
#undef SAVE_IEEE_XSTATE
    *status=sw & 32u;
    return result;
}
