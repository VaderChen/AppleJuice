#pragma once
/* 宿主解碼器與客體例外處理器共用固定寬度。所有位址均屬客體。 */
typedef struct {
    unsigned long long left, right, destination, next_ip;
    unsigned operation, lanes, immediate, integer_width;
    unsigned input_format, result_format, input_bytes, result_bytes;
    unsigned clear_tail, flags_result;
} IeeeSimdContext;
