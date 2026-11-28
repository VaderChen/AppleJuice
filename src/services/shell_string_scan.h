#pragma once

/* 常駐入口及宿主服務用相同的碼元與位移。需要 ANSI 解碼或語系排序時回到原有服務。 */
typedef __UINTPTR_TYPE__ ShellScanAddress;
typedef unsigned (*ShellScanRead)(void *, ShellScanAddress, unsigned);

static inline unsigned shell_ascii_fold(unsigned c) {
    return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
}

static inline int shell_scan_simple(unsigned c, unsigned unit, int fold) {
    if (fold) return c >= 0x20 && c < 0x7f;
    return unit == 2 || c < 0x80;
}

static inline int shell_scan_char(void *context, ShellScanRead read, ShellScanAddress start,
                                  ShellScanAddress end, unsigned needle, unsigned unit,
                                  int reverse, int fold, ShellScanAddress *result) {
    *result = 0;
    if (!start) return 1;
    if (!needle) {
        if (unit == 2 && !reverse && !fold) {
            while (read(context, start, unit)) start += unit;
            *result = start;
        }
        return 1;
    }
    if (!shell_scan_simple(needle, unit, fold)) return 0;
    if (fold) needle = shell_ascii_fold(needle);
    for (ShellScanAddress p = start; ; p += unit) {
        /* A 版包括 end 字元，W 版在 end 之前停止。 */
        if (reverse && end && (p > end || (p == end && unit == 2))) return 1;
        unsigned c = read(context, p, unit);
        if (!c) return 1;
        if (!shell_scan_simple(c, unit, fold)) return 0;
        if ((fold ? shell_ascii_fold(c) : c) == needle) {
            *result = p;
            if (!reverse) return 1;
        }
    }
}

static inline int shell_scan_cspn(void *context, ShellScanRead read, ShellScanAddress start,
                                  ShellScanAddress reject, unsigned unit, int fold,
                                  ShellScanAddress *result) {
    *result = 0;
    if (!start || !reject) return 1;
    for (ShellScanAddress p = start; ; p += unit) {
        unsigned c = read(context, p, unit);
        *result = (p - start) / unit;
        if (!c) return 1;
        if (!shell_scan_simple(c, unit, fold)) return 0;
        if (fold) c = shell_ascii_fold(c);
        for (ShellScanAddress q = reject; ; q += unit) {
            unsigned delimiter = read(context, q, unit);
            if (!delimiter) break;
            if (!shell_scan_simple(delimiter, unit, fold)) return 0;
            if (c == (fold ? shell_ascii_fold(delimiter) : delimiter)) return 1;
        }
    }
}

static inline unsigned shell_decimal(void *context, ShellScanRead read, ShellScanAddress text, unsigned unit) {
    if (!text) return 0;
    unsigned c = read(context, text, unit), value = 0;
    int negative = c == '-';
    if (negative) {
        text += unit;
        c = read(context, text, unit);
    }
    while (c >= '0' && c <= '9') {
        value = value * 10u + (c - '0');
        text += unit;
        c = read(context, text, unit);
    }
    return negative ? 0u - value : value;
}
