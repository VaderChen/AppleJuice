#pragma once
/* 私有客體 ABI。浮點運算元及結果均保存原始位元，以保留 NaN payload 與負零。
   dot 每一層加法都使用上一層已經過回呼修正的值。 */
typedef unsigned long long IeeeBits;
typedef struct {
    IeeeBits first, second, result;
    unsigned operation, raised;
} IeeeSimdLane;
typedef int (__cdecl *IeeeLaneVisitor)(IeeeSimdLane *, void *);
typedef struct {
    unsigned operation, lanes, immediate, integer_width, mxcsr;
    unsigned raised;
    IeeeBits first[4], second[4], result[4];
} IeeeSimdVector;
