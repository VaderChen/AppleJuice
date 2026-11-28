#pragma once
/* Windows 浮點例外的客體資料格式。數值欄保留 16 bytes，後接有效位元與格式；
   三份數值各以 16 bytes 對齊。回呼可就地改寫結果、捨入模式與例外遮罩。 */
typedef struct {
    _Alignas(16) union { double real; unsigned char bytes[16]; } value;
    unsigned type;
} IeeeValue;
typedef struct {
    unsigned environment, cause, enable, status;
    IeeeValue first, second, result;
} IeeeRecord;
_Static_assert(sizeof(IeeeRecord) == 112 && __builtin_offsetof(IeeeRecord, result) == 80,
               "Windows IEEE record ABI");

/* FSW／MXCSR 的五個 IEEE 旗標在硬體及 CRT 記錄中的順序不同。
   Denormal operand 沒有對應的 _FPIEEE_EXCEPTION_FLAGS 欄位。 */
static inline unsigned ieee_flags(unsigned fp) {
    return ((fp & 1) << 4) | ((fp & 4) << 1) | ((fp & 8) >> 1) |
           ((fp & 16) >> 3) | ((fp & 32) >> 5);
}
static inline unsigned fp_flags(unsigned ieee) {
    return ((ieee & 16) >> 4) | ((ieee & 8) >> 1) | ((ieee & 4) << 1) |
           ((ieee & 2) << 3) | ((ieee & 1) << 5);
}

typedef int (__cdecl *IeeeHandler)(IeeeRecord *);
