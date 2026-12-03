#include "guest_text_memory.h"
#include "pdh_path_parse.h"

HOST int CALL IsDBCSLeadByte(unsigned char);
static int pdh_guest_lead(unsigned ch) { return IsDBCSLeadByte((unsigned char)ch); }

static inline PdhPathMemory pdh_guest_memory(unsigned width)
{
    const PdhPathMemory io = {0, sizeof(void *), width, guest_text_read, guest_text_write,
                              guest_text_copy, pdh_guest_lead};
    return io;
}

#define PDH_PATH_ENTRIES(suffix, width) \
    ENTRY uint32_t CALL ScanPdhParseCounterPath##suffix(const void *input, void *output, uint32_t *size, uint32_t flags) { \
        return pdh_parse_counter_path(pdh_guest_memory(width), (uintptr_t)input, (uintptr_t)output, (uintptr_t)size, flags); \
    } \
    ENTRY uint32_t CALL ScanPdhParseInstanceName##suffix(const void *input, void *name, uint32_t *name_size, void *parent, uint32_t *parent_size, uint32_t *index) { \
        return pdh_parse_instance_name(pdh_guest_memory(width), (uintptr_t)input, (uintptr_t)name, (uintptr_t)name_size, \
                                       (uintptr_t)parent, (uintptr_t)parent_size, (uintptr_t)index); \
    }
PDH_PATH_ENTRIES(A, 1)
PDH_PATH_ENTRIES(W, 2)
#undef PDH_PATH_ENTRIES
