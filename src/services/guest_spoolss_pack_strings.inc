#include "spoolss_pack_strings.h"

static uintptr_t spool_read_direct(void *context, uintptr_t at, unsigned bytes)
{
    (void)context;
    uintptr_t value = 0;
    for (unsigned i = 0; i < bytes; ++i)
        value |= (uintptr_t)*(const unsigned char *)(at + i) << (8 * i);
    return value;
}

static void spool_write_direct(void *context, uintptr_t at, unsigned bytes, uintptr_t value)
{
    (void)context;
    for (unsigned i = 0; i < bytes; ++i)
        *(unsigned char *)(at + i) = (unsigned char)(value >> (8 * i));
}

static void spool_copy_direct(void *context, uintptr_t to, uintptr_t from, size_t bytes)
{
    (void)context;
    if (to > from && to - from < bytes) {
        while (bytes) {
            --bytes;
            *(unsigned char *)(to + bytes) = *(const unsigned char *)(from + bytes);
        }
    } else {
        for (size_t i = 0; i < bytes; ++i)
            *(unsigned char *)(to + i) = *(const unsigned char *)(from + i);
    }
}

__declspec(dllexport) void *__stdcall SpoolPackStrings(const void *sources, void *destination,
        const uint32_t *offsets, void *end)
{
    const SpoolStringMemory io = {NULL, sizeof(void *), spool_read_direct, spool_write_direct, spool_copy_direct};
    return (void *)spool_pack_strings(io, (uintptr_t)sources, (uintptr_t)destination, (uintptr_t)offsets, (uintptr_t)end);
}
