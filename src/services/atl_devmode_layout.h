#pragma once
// DEVMODE 的兩個固定長度名稱在 A／W 中寬度不同，兩個 Windows ABI 的其餘欄位配置相同。
enum {
    atl_device_name_units = 32,
    atl_device_form_a = 70, atl_device_form_w = 102,
    atl_device_tail_a = 102, atl_device_tail_w = 166,
    atl_device_size_a = 156, atl_device_size_w = 220,
    atl_dm_size_a = 36, atl_dm_extra_w = 70
};
