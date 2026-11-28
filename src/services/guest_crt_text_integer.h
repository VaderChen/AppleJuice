#pragma once
#include "crt_text_integer.h"

typedef struct {
    const void *source;
    __UINTPTR_TYPE__ locale;
    unsigned flags;
} GuestIntegerInput;
static unsigned guest_integer_read(void *opaque, __SIZE_TYPE__ index) {
    const GuestIntegerInput *in = (const GuestIntegerInput *)opaque;
    if (in->flags & CrtIntWide) return ((const unsigned short *)in->source)[index];
    return ((const unsigned char *)in->source)[index];
}
static int guest_integer_space(void *opaque, unsigned c) {
    const GuestIntegerInput *in = (const GuestIntegerInput *)opaque;
#ifdef __i386__
    return in->flags & CrtIntWide ? _iswspace_l(c, in->locale) : _isspace_l(c, in->locale);
#else
    return in->flags & CrtIntWide ? guest_text__iswspace_l(c, in->locale) : guest_text__isspace_l(c, in->locale);
#endif
}
static __attribute__((noinline)) CrtIntWord guest_read_integer(const void *source, void **end, int radix,
                                                               __UINTPTR_TYPE__ locale, unsigned flags) {
    if (end) *end = (void *)source;
    if (!source || (radix && (radix < 2 || radix > 36))) {
        if (!source && (flags & CrtIntNullZero)) return 0;
        if (flags & CrtIntPreValidation) {
            /* 舊版先讀取輸入，無效進位直接回零並保留 errno。 */
            if (flags & CrtIntWide) (void)*(const volatile unsigned short *)source;
            else (void)*(const volatile unsigned char *)source;
            return 0;
        }
#ifdef __i386__
        _set_errno(22);
        _invalid_parameter_noinfo();
#else
        *guest_text__errno() = 22;
        host__invalid_parameter_noinfo();
#endif
        return 0;
    }
    GuestIntegerInput input = {source, locale, flags};
    CrtIntegerResult result = crt_scan_integer(&input, guest_integer_read, guest_integer_space, flags, (unsigned)radix);
    if (result.range_error) {
#ifdef __i386__
        _set_errno(34);
#else
        *guest_text__errno() = 34;
#endif
    }
    if (end) *end = (unsigned char *)source + result.consumed * ((flags & CrtIntWide) ? 2 : 1);
    return result.value;
}

#define CRT_DECIMAL(name,T,flags) \
    CRT_PARSE_EXPORT T CRT_PARSE_NAME(name)(const void *source) { \
        return (T)guest_read_integer(source, 0, 10, 0, (flags) | CrtIntDecimal); }
#define CRT_DECIMAL_L(name,T,flags) \
    CRT_PARSE_EXPORT T CRT_PARSE_NAME(name)(const void *source, __UINTPTR_TYPE__ locale) { \
        return (T)guest_read_integer(source, 0, 10, locale, (flags) | CrtIntDecimal); }
#define CRT_RADIX(name,T,flags) \
    CRT_PARSE_EXPORT T CRT_PARSE_NAME(name)(const void *source, void **end, int radix) { \
        return (T)guest_read_integer(source, end, radix, 0, flags); }
#define CRT_RADIX_L(name,T,flags) \
    CRT_PARSE_EXPORT T CRT_PARSE_NAME(name)(const void *source, void **end, int radix, __UINTPTR_TYPE__ locale) { \
        return (T)guest_read_integer(source, end, radix, locale, flags); }
#include "crt_text_integer_entries.inc"
#undef CRT_DECIMAL
#undef CRT_DECIMAL_L
#undef CRT_RADIX
#undef CRT_RADIX_L
#undef CRT_PARSE_EXPORT
#undef CRT_PARSE_NAME
