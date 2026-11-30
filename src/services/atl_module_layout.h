#pragma once
#include "atl_window_layout.h"

/* 舊 COM 模組可只提供截至第三個臨界區段的前綴。新版 COM 模組將回呼表置於兩個 DWORD 後。 */
static inline unsigned atl_module_section_size(unsigned unit) {
    return unit == 4 ? 24 : 40;
}
static inline unsigned atl_module_v1_size(unsigned unit) {
    return 7 * unit + 3 * atl_module_section_size(unit);
}
static inline unsigned atl_module_term_head(unsigned unit, int legacy) {
    return legacy ? atl_window_head_offset(unit, 1) + 6 * unit : 8;
}
static inline unsigned atl_module_term_lock(unsigned unit, int legacy) {
    return legacy ? 7 * unit : 8 + unit;
}
static inline int atl_module_valid_size(unsigned unit, unsigned size) {
    unsigned full = atl_module_term_head(unit, 1) + unit;
    return size == atl_module_v1_size(unit) || size == full || (unit == 8 && size == full + unit);
}
