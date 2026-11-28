#include "crt_ieee_record.h"

__declspec(dllimport) void __stdcall RaiseException(unsigned, unsigned, unsigned, const __UINTPTR_TYPE__ *);

ENTRY double __cdecl frameRaiseIeee(unsigned fpe, unsigned operation, double argument,
                                    double proposed, __UINTPTR_TYPE__ control, void *reserved) {
    (void)reserved;
    IeeeRecord record = {0};
    unsigned mxcsr;
    __asm__ volatile("stmxcsr %0" : "=m"(mxcsr));
#ifdef _WIN64
    unsigned masks = (unsigned)control >> 7;
    unsigned rounding = ((unsigned)control >> 13) & 3;
    unsigned precision = 0;
    unsigned status = mxcsr;
#else
    unsigned short status;
    __asm__ volatile("fnstsw %0" : "=a"(status));
    unsigned masks = (unsigned)control;
    unsigned rounding = ((unsigned)control >> 10) & 3;
    unsigned pc = ((unsigned)control >> 8) & 3;
    unsigned precision = pc == 2 ? 1 : (pc == 0 ? 2 : 0);
#endif
    record.environment = rounding | (precision << 2) | ((operation & 0xfff) << 5);
    record.cause = ((fpe & 16) >> 4) | (fpe & 2) | ((fpe & 1) << 2) | ((fpe & 12) << 1);
    record.enable = ieee_flags(~masks);
    record.status = ieee_flags(status);
    record.first.type = record.result.type = 3; /* 有效的 binary64 */
    record.first.value.real = argument;
    record.result.value.real = proposed;
    const unsigned code = fpe & 8 ? 0xc0000090u : fpe & 4 ? 0xc000008eu :
                          fpe & 1 ? 0xc0000091u : fpe & 2 ? 0xc0000093u : 0xc000008fu;
    const __UINTPTR_TYPE__ parameter = (__UINTPTR_TYPE__)&record;
    mxcsr &= ~0x3fu;
    __asm__ volatile("ldmxcsr %0" : : "m"(mxcsr));
#ifndef _WIN64
    __asm__ volatile("fnclex");
#endif
    RaiseException(code, 0, 1, &parameter);
    rounding = record.environment & 3;
    masks &= ~fp_flags(record.enable);
#ifdef _WIN64
    mxcsr = ((unsigned)control & ~0x7f80u) | ((masks & 63) << 7) | (rounding << 13);
#else
    precision = (record.environment >> 2) & 7;
    if (precision <= 2) pc = precision == 0 ? 3 : (precision == 1 ? 2 : 0);
    unsigned short cw = (unsigned short)((control & ~0xf3fu) | (pc << 8) | (rounding << 10) | (masks & 63));
    __asm__ volatile("fldcw %0" : : "m"(cw));
    __asm__ volatile("stmxcsr %0" : "=m"(mxcsr));
    mxcsr = (mxcsr & ~0x7f80u) | ((masks & 63) << 7) | (rounding << 13);
#endif
    __asm__ volatile("ldmxcsr %0" : : "m"(mxcsr));
    return record.result.value.real;
}

typedef int (__cdecl *IeeeHardwareFilter)(unsigned, void *, IeeeHandler);
#ifndef _WIN64
int __cdecl filter_x87(unsigned, void *, IeeeHandler, int);
#endif

enum IeeeVersion { IeeeModern, IeeeVC9, IeeeClassic };

/* 各版 CRT 的 SIMD 指令表由呼叫端選定。軟體例外沿用拋出端的紀錄，
   Win32 的一般硬體例外則取自 FSAVE；多重例外才使用擴充暫存器。 */
static int dispatch_ieee(unsigned code, const ObjectPointers *ep, IeeeHandler handler,
                         IeeeHardwareFilter simd, enum IeeeVersion version) {
    const int standard = (code - 0xc000008eu <= 3u) || code == 0xc0000093u;
    const int multiple = code - 0xc00002b4u <= 1u;
#ifdef _WIN64
    if (!standard && !(version==IeeeVC9 && multiple)) return 0;
    const int reset_x87=version==IeeeVC9;
#else
    if (!standard && !(version!=IeeeClassic && multiple)) return 0;
    const int reset_x87=1;
#endif
    if (reset_x87)
        __asm__ volatile("fninit" ::: "st", "st(1)", "st(2)", "st(3)", "st(4)", "st(5)", "st(6)", "st(7)", "memory");
    IeeeRecord *software = (IeeeRecord *)ep->record->info[0];
    if (software) {
#ifndef _WIN64
        /* 在回呼之前保留原始 CONTEXT，即使回呼改動 EXCEPTION_POINTERS。 */
        unsigned char *context = ep->context;
#endif
        const int disposition = handler(software);
#ifndef _WIN64
        if (standard && disposition == -1) context[32] = 0;
#endif
        return disposition;
    }
#ifdef _WIN64
    /* VC9 的 Win64 多重例外分支只派送軟體提供的紀錄。
       正常 CPU SIMD 故障在 Win64 由個別的浮點例外碼進入。 */
    if (multiple) return 0;
#else
    if (standard) return filter_x87(code,ep->context,handler,version==IeeeClassic);
    if ((*(const unsigned *)ep->context & 0x10020u) != 0x10020u) return 0;
#endif
    return simd(code, ep->context, handler);
}

ENTRY int __cdecl frameDispatchIeee(unsigned code,const ObjectPointers *ep,
                                    IeeeHandler handler,IeeeHardwareFilter simd) {
    return dispatch_ieee(code,ep,handler,simd,IeeeModern);
}

/* 兩個私有 PE 的連結位址由載入器填入唯讀資料；浮點回呼全程沿用客體 ABI。 */
ENTRY __attribute__((section(".rdata$ieee"))) IeeeHardwareFilter const volatile frameSimdFilter[2]={0};
ENTRY int __cdecl frameFilterIeee(unsigned code,const ObjectPointers *ep,IeeeHandler handler) {
    return dispatch_ieee(code,ep,handler,frameSimdFilter[0],IeeeModern);
}
ENTRY int __cdecl frameFilterIeee90(unsigned code,const ObjectPointers *ep,IeeeHandler handler) {
    return dispatch_ieee(code,ep,handler,frameSimdFilter[1],IeeeVC9);
}

#ifndef _WIN64
ENTRY int __cdecl frameFilterIeeeClassic(unsigned code,const ObjectPointers *ep,IeeeHandler handler) {
    return dispatch_ieee(code,ep,handler,0,IeeeClassic);
}
#endif
