/* Windows CRT 的抽象控制字（_MCW_*／_SW_*）與 x87／SSE2 原始控制字的換算；宿主慢路徑與客體常式共用。
 * x87 與 SSE2 共用例外遮罩及捨入，精度、無限控制與次正規數模式分屬不同單元。
 * 由 crt_control_word.hpp 包進 C++ 命名空間（constexpr），C 客體常式直接引入。 */
#ifndef X64ARM_CRT_CONTROL_FN
#define X64ARM_CRT_CONTROL_FN static __attribute__((always_inline)) inline
#endif
enum { crt_control_common = 0x8031f, crt_control_x87 = 0x8031f | 0x70000, crt_control_sse = 0x8031f | 0x3000000 };

/* 原始位元 0～5（無效、次正規、除零、溢位、下溢、不精確）對應抽象值 0x10、0x80000、8、4、2、1。 */
X64ARM_CRT_CONTROL_FN unsigned exception_word(unsigned raw) {
    return ((raw & 1U) << 4) | ((raw & 2U) << 18) | ((raw & 4U) << 1) | ((raw & 8U) >> 1) | ((raw & 16U) >> 3) | ((raw & 32U) >> 5);
}
X64ARM_CRT_CONTROL_FN unsigned exception_bits(unsigned word) {
    return ((word >> 4) & 1U) | ((word >> 18) & 2U) | ((word >> 1) & 4U) | ((word << 1) & 8U) | ((word << 3) & 16U) | ((word << 5) & 32U);
}
X64ARM_CRT_CONTROL_FN unsigned x87_word(unsigned raw) {
    const unsigned precision = raw & 0x300;
    return exception_word(raw) | ((raw >> 2) & 0x300) |
        (precision == 0 ? 0x20000U : precision == 0x200 ? 0x10000U : 0U) |
        ((raw & 0x1000) ? 0x40000U : 0U);
}
X64ARM_CRT_CONTROL_FN unsigned sse_word(unsigned raw) {
    const unsigned flush = raw & 0x8000, zero = raw & 0x40;
    return exception_word(raw >> 7) | ((raw >> 5) & 0x300) |
        (flush ? (zero ? 0x1000000U : 0x3000000U) : (zero ? 0x2000000U : 0U));
}
X64ARM_CRT_CONTROL_FN unsigned merge(unsigned old, unsigned requested, unsigned mask) {
    return (old & ~mask) | (requested & mask);
}
X64ARM_CRT_CONTROL_FN unsigned short update_x87(unsigned short raw, unsigned requested, unsigned mask) {
    const unsigned old = x87_word(raw), word = merge(old, requested, mask & crt_control_x87);
    const unsigned precision = word & 0x30000;
    const unsigned encoded = exception_bits(word) | ((word & 0x300) << 2) |
        (precision == 0 ? 0x300U : precision == 0x10000 ? 0x200U : 0U) |
        ((word & 0x40000) ? 0x1000U : 0U);
    return word == old ? raw : (unsigned short)((raw & ~0x1f3fU) | encoded);
}
/* 相同控制字不重載 MXCSR，黏滯旗標保留；clear_status：實際重載時一併清除旗標（x86 的 CRT）。 */
X64ARM_CRT_CONTROL_FN unsigned update_sse(unsigned raw, unsigned requested, unsigned mask, int clear_status) {
    const unsigned old = sse_word(raw), word = merge(old, requested, mask & crt_control_sse);
    const unsigned denormal = word & 0x3000000;
    const unsigned encoded = (exception_bits(word) << 7) | ((word & 0x300) << 5) |
        (denormal == 0x1000000 ? 0x8040U : denormal == 0x2000000 ? 0x40U : denormal == 0x3000000 ? 0x8000U : 0U);
    return word == old ? raw : (raw & ~(clear_status ? 0xffffU : 0xffc0U)) | encoded;
}
X64ARM_CRT_CONTROL_FN unsigned combined(unsigned x87, unsigned sse) {
    return x87 | sse | (((x87 ^ sse) & crt_control_common) ? 0x80000000U : 0U);
}
