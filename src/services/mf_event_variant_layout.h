#pragma once

// 依 VARTYPE 決定事件串流中的元素寬度。固定寬度向量的計數單位是元素。
inline constexpr unsigned mf_event_scalar_size(unsigned type) {
    switch (type) {
    case 16: case 17: return 1;
    case 2: case 11: case 18: return 2;
    case 3: case 4: case 10: case 19: case 22: case 23: return 4;
    case 5: case 6: case 7: case 20: case 21: case 64: return 8;
    default: return 0;
    }
}

inline constexpr unsigned mf_event_vector_size(unsigned type) {
    switch (type) {
    case 0x1002: case 0x1003: case 0x1004: case 0x1005:
    case 0x1010: case 0x1011: case 0x1012: case 0x1013: case 0x1014: case 0x1015:
        return mf_event_scalar_size(type & 0xfff);
    default: return 0;
    }
}
