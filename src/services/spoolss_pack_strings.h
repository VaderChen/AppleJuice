#pragma once
#include <stddef.h>
#include <stdint.h>

/* PackStrings 在宿主慢路徑及客體常式共用相同的指標欄位、字串順序和終止條件。 */
typedef struct {
    void *context;
    unsigned pointer_bytes;
    uintptr_t (*read)(void *, uintptr_t, unsigned);
    void (*write_pointer)(void *, uintptr_t, unsigned, uintptr_t);
    void (*copy_bytes)(void *, uintptr_t, uintptr_t, size_t);
} SpoolStringMemory;

static inline uintptr_t spool_pack_strings(SpoolStringMemory io, uintptr_t sources,
        uintptr_t destination, uintptr_t offsets, uintptr_t end)
{
    const uintptr_t mask = io.pointer_bytes == 4 ? UINT32_MAX : UINTPTR_MAX;
    for (;;) {
        uint32_t field = (uint32_t)io.read(io.context, offsets, 4);
        if (field == UINT32_MAX) return end;
        uintptr_t source = io.read(io.context, sources, io.pointer_bytes);
        uintptr_t address = 0;
        if (source) {
            size_t bytes = 0;
            while (io.read(io.context, (source + bytes) & mask, 2)) bytes += 2;
            bytes += 2;
            end = (end - bytes) & mask;
            io.copy_bytes(io.context, end, source, bytes);
            address = end;
        }
        io.write_pointer(io.context, (destination + field) & mask, io.pointer_bytes, address);
        offsets = (offsets + 4) & mask;
        sources = (sources + io.pointer_bytes) & mask;
    }
}
