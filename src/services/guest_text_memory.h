#pragma once
#include <stddef.h>
#include <stdint.h>

static uintptr_t guest_text_read(void *context, uintptr_t at, unsigned bytes)
{
    (void)context;
    uintptr_t value = 0;
    for (unsigned i = 0; i < bytes; ++i)
        value |= (uintptr_t)*(const unsigned char *)(at + i) << (8 * i);
    return value;
}

static void guest_text_write(void *context, uintptr_t at, unsigned bytes, uintptr_t value)
{
    (void)context;
    for (unsigned i = 0; i < bytes; ++i)
        *(unsigned char *)(at + i) = (unsigned char)(value >> (8 * i));
}

static void guest_text_copy(void *context, uintptr_t to, uintptr_t from, size_t bytes)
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
