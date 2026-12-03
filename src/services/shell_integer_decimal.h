#pragma once
#include <stdint.h>

/* 十進位文字最多 20 個碼元，含負號。以無號大小處理 INT64_MIN。 */
static inline unsigned shell_integer_decimal(uint64_t value, uint16_t digits[21])
{
    const unsigned negative = (unsigned)(value >> 63);
    uint64_t magnitude = negative ? (uint64_t)0 - value : value;
    unsigned used = 0;
    do {
        const uint64_t next = magnitude / 10;
        digits[used++] = (uint16_t)('0' + (unsigned)(magnitude - next * 10));
        magnitude = next;
    } while (magnitude);
    if (negative) digits[used++] = '-';
    for (unsigned left = 0; left < used / 2; ++left) {
        const unsigned right = used - 1 - left;
        const uint16_t saved = digits[left];
        digits[left] = digits[right];
        digits[right] = saved;
    }
    digits[used] = 0;
    return used;
}
