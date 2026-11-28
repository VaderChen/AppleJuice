#pragma once

/* 整數格式化共用除法與反轉流程；錯誤交回原服務以保留清空、errno 與 handler。 */
static __attribute__((noinline)) int format_integer(unsigned long long value, unsigned bits, unsigned is_signed,
    void *buffer, __SIZE_TYPE__ capacity, unsigned radix, unsigned wide) {
    if (!buffer || !capacity || radix < 2 || radix > 36) return 0;
    unsigned long long mask = bits == 32 ? 0xffffffffULL : ~0ULL;
    value &= mask;
    unsigned negative = is_signed && radix == 10 && (value >> (bits - 1));
    if (negative) value = (0 - value) & mask;
    unsigned char scratch[65]; unsigned count = 0;
    do {
#ifdef __i386__
        unsigned digit;
        unsigned long long quotient = RtlExtendedLargeIntegerDivide(value, radix, &digit);
#else
        unsigned long long quotient = value / radix;
        unsigned digit = (unsigned)(value - quotient * radix);
#endif
        scratch[count++] = (unsigned char)(digit < 10 ? '0' + digit : 'a' + digit - 10);
        value = quotient;
    } while (value);
    if (negative) scratch[count++] = '-';
    if (count >= capacity) return 0;
    if (wide) {
        unsigned short *out = (unsigned short *)buffer;
        for (unsigned n = 0; n < count; ++n) out[n] = scratch[count - n - 1];
        out[count] = 0;
    } else {
        unsigned char *out = (unsigned char *)buffer;
        for (unsigned n = 0; n < count; ++n) out[n] = scratch[count - n - 1];
        out[count] = 0;
    }
    return 1;
}
