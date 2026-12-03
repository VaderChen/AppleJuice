/* 客體內完成百分之一分貝與 16 位振幅的換算。表格每格為 0.1 dB。 */
#include <stdint.h>

#ifdef __i386__
#define QUARTZ_CALL __attribute__((stdcall))
#else
#define QUARTZ_CALL
#endif

static const uint16_t amplitude[] = {
#include "quartz_attenuation.inc"
};
enum { steps = sizeof(amplitude) / sizeof(amplitude[0]) };

int32_t QUARTZ_CALL DBToAmpFactor(int32_t db) {
    if (db >= 0) return UINT16_MAX;
    if (db <= -(10 * steps - 5)) return 0;
    return amplitude[(5 - db) / 10];
}

int32_t QUARTZ_CALL AmpFactorToDB(int32_t factor) {
    if ((uint32_t)factor > UINT16_MAX) return 0;
    if (!factor) return -10 * steps;
    /* 相同振幅可由數個衰減級距產生，取仍能達到該振幅的最大衰減。 */
    unsigned low = 0, high = steps;
    while (low + 1 < high) {
        const unsigned middle = low + (high - low) / 2;
        if (amplitude[middle] >= factor) low = middle;
        else high = middle;
    }
    return -10 * (int32_t)low;
}
