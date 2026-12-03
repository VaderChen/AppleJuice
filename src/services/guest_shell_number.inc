#include "shell_integer_decimal.h"

__declspec(dllimport) int __stdcall Int64ToString(int64_t, uint16_t *, unsigned, int, const void *, unsigned);

__declspec(dllexport) int __stdcall ScanInt64ToString(int64_t value, uint16_t *out,
        unsigned capacity, int localized, const void *format, unsigned fields)
{
    if (localized) return Int64ToString(value, out, capacity, localized, format, fields);
    if (!out || !capacity || capacity > 0x7fffffffU) return 0;
    uint16_t digits[21];
    const unsigned length = shell_integer_decimal((uint64_t)value, digits);
    const unsigned copied = length < capacity ? length : capacity - 1;
    for (unsigned i = 0; i < copied; ++i) out[i] = digits[i];
    out[copied] = 0;
    return length < capacity ? (int)length : 0;
}

__declspec(dllexport) int __stdcall ScanLargeIntegerToString(const int64_t *value, uint16_t *out,
        unsigned capacity, int localized, const void *format, unsigned fields)
{
    return ScanInt64ToString(*value, out, capacity, localized, format, fields);
}
