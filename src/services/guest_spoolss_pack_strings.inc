#include "guest_text_memory.h"
#include "spoolss_pack_strings.h"

__declspec(dllexport) void *__stdcall SpoolPackStrings(const void *sources, void *destination,
        const uint32_t *offsets, void *end)
{
    const SpoolStringMemory io = {NULL, sizeof(void *), guest_text_read, guest_text_write, guest_text_copy};
    return (void *)spool_pack_strings(io, (uintptr_t)sources, (uintptr_t)destination, (uintptr_t)offsets, (uintptr_t)end);
}
