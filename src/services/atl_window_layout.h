#pragma once
/* Windows 客體 ABI。舊版將三個臨界區段嵌在 COM 模組，新版另有視窗模組。 */
static inline unsigned atl_window_lock_offset(unsigned unit, int legacy) {
    unsigned section = unit == 4 ? 24 : 40;
    return legacy ? 7 * unit + section : unit;
}
static inline unsigned atl_window_head_offset(unsigned unit, int legacy) {
    unsigned section = unit == 4 ? 24 : 40;
    return atl_window_lock_offset(unit, legacy) + (legacy ? 2 * section + unit : section);
}
static inline unsigned atl_window_module_size(unsigned unit) {
    return atl_window_head_offset(unit, 0) + 2 * unit + 8;
}
/* WNDCLASSEX 後依序接原類別名稱、原視窗程序、游標名稱與 BOOL。 */
static inline unsigned atl_window_atom_offset(unsigned unit) {
    return (unit == 4 ? 48U : 80U) + 3 * unit + 4;
}
