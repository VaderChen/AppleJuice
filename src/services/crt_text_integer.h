#pragma once

/* 只向讀取器索取下一個必須判斷的碼元，讀到分隔字元即可結束。 */
enum CrtIntegerFlags {
    CrtIntWide = 1, CrtInt64 = 2, CrtIntUnsigned = 4, CrtIntDecimal = 8,
    CrtIntLocale = 16, CrtIntWrap = 32, CrtIntNegateOverflow = 64, CrtIntAsciiDigits = 128,
    CrtIntNullZero = 256, CrtIntPreValidation = 512
};
typedef unsigned long long CrtIntWord;
typedef struct {
    CrtIntWord value;
    __SIZE_TYPE__ consumed;
    int range_error;
} CrtIntegerResult;

static inline unsigned crt_integer_digit(unsigned c, unsigned flags) {
    if (c - '0' < 10) return c - '0';
    if ((c | 32U) - 'a' < 26) return (c | 32U) - 'a' + 10;
    if (c < 128 || !(flags & CrtIntWide) || (flags & CrtIntAsciiDigits)) return 36;
    /* Windows 的寬字元整數轉換採用固定的十進位數字區段。 */
    static const unsigned short zero[] = {
        0x0660,0x06f0,0x0966,0x09e6,0x0a66,0x0ae6,0x0b66,0x0c66,0x0ce6,
        0x0d66,0x0e50,0x0ed0,0x0f20,0x1040,0x17e0,0x1810,0xff10
    };
    for (unsigned i = 0; i < sizeof zero / sizeof *zero; ++i) {
        if (c - zero[i] < 10) return c - zero[i];
        if (c < zero[i]) break;
    }
    return 36;
}

typedef unsigned (*CrtIntegerRead)(void *, __SIZE_TYPE__);
typedef int (*CrtIntegerSpace)(void *, unsigned);
static inline CrtIntegerResult crt_scan_integer(void *context, CrtIntegerRead read_unit, CrtIntegerSpace nonascii_space,
                                                unsigned flags, unsigned radix) {
    CrtIntegerResult result = {0, 0, 0};
    __SIZE_TYPE__ at = 0;
    unsigned c = read_unit(context, at);
    while (c == ' ' || c - 9 < 5 || (c >= 128 && nonascii_space(context, c)))
        c = read_unit(context, ++at);
    const unsigned negative = c == '-';
    if (negative || c == '+') c = read_unit(context, ++at);
    if ((!radix || radix == 16) && !crt_integer_digit(c, flags)) {
        const unsigned next = read_unit(context, at + 1);
        if ((next | 32U) == 'x') {
            radix = 16;
            at += 2;
            c = read_unit(context, at);
        } else if (!radix) radix = 8;
    }
    if (!radix) radix = 10;
    const CrtIntWord mask = flags & CrtInt64 ? ~0ULL : 0xffffffffULL;
    const CrtIntWord limit = flags & CrtIntUnsigned ? mask : (mask >> 1) + negative;
    CrtIntWord cutoff = 0;
    unsigned last = 0;
    if (!(flags & CrtIntWrap)) {
#if defined(__i386__) && defined(_WIN32)
        cutoff = RtlExtendedLargeIntegerDivide(limit, radix, &last);
#else
        cutoff = limit / radix;
        last = (unsigned)(limit - cutoff * radix);
#endif
    }
    for (unsigned digit; (digit = crt_integer_digit(c, flags)) < radix; c = read_unit(context, at)) {
        if (!(flags & CrtIntWrap) && (result.value > cutoff || (result.value == cutoff && digit > last)))
            result.range_error = 1;
        if (!result.range_error) result.value = result.value * radix + digit;
        result.consumed = ++at;
    }
    if (result.range_error) result.value = limit;
    if (negative && (!result.range_error || !(flags & CrtIntUnsigned) || (flags & CrtIntNegateOverflow)))
        result.value = 0 - result.value;
    result.value &= mask;
    return result;
}
