/* 浮點控制與狀態家族（Win64）：只讀寫呼叫者的 MXCSR，全程在客體執行，不經宿主服務。
 * 會呼叫無效參數處理常式的引數（精度／無限控制遮罩、_controlfp_s 的未定義位元）交回原宿主服務。
 * 有輸出指標者先寫入結果再改控制字，寫入故障時 MXCSR 維持原狀。 */
#include "crt_control_word.h"
INLINE unsigned read_control(void) {
    unsigned value;
    __asm__ volatile("stmxcsr %0" : "=m"(value));
    return value;
}
INLINE void write_control(unsigned value) { __asm__ volatile("ldmxcsr %0" : : "m"(value)); }
enum { crt_control_unsupported = 0x70000, crt_control_defined = 0x30f031f, crt_status_all = 0x8001f };
INLINE unsigned change_control(unsigned requested, unsigned mask) {
    const unsigned raw = read_control(), updated = update_sse(raw, requested, mask, 0);
    if (updated != raw) write_control(updated);
    return sse_word(updated);
}
EXPORT unsigned (*volatile host__control87)(unsigned, unsigned);
EXPORT unsigned (*volatile host__controlfp)(unsigned, unsigned);
EXPORT int (*volatile host__controlfp_s)(unsigned *, unsigned, unsigned);
EXPORT unsigned guest__control87(unsigned requested, unsigned mask) {
    return mask & crt_control_unsupported ? host__control87(requested, mask) : change_control(requested, mask);
}
EXPORT unsigned guest__controlfp(unsigned requested, unsigned mask) {
    return mask & crt_control_unsupported ? host__controlfp(requested, mask) : change_control(requested, mask & ~0x80000U);
}
EXPORT int guest__controlfp_s(unsigned *current, unsigned requested, unsigned mask) {
    const unsigned effective = mask & ~0x80000U;
    if ((effective & crt_control_unsupported) || (requested & effective & ~(unsigned)crt_control_defined))
        return host__controlfp_s(current, requested, mask);
    const unsigned raw = read_control(), updated = update_sse(raw, requested, effective, 0);
    if (current) *(volatile unsigned *)current = sse_word(updated);
    if (updated != raw) write_control(updated);
    return 0;
}
EXPORT unsigned guest__statusfp(void) { return exception_word(read_control()); }
EXPORT unsigned guest__status87(void) { return exception_word(read_control()); }
INLINE unsigned take_status(void) {
    const unsigned raw = read_control();
    if (raw & 63U) write_control(raw & ~63U);
    return exception_word(raw);
}
EXPORT unsigned guest__clearfp(void) { return take_status(); }
EXPORT unsigned guest__clear87(void) { return take_status(); }
EXPORT int guest_fetestexcept(int requested) { return (int)(exception_word(read_control()) & (unsigned)requested); }
EXPORT int guest_feclearexcept(int requested) {
    const unsigned raw = read_control(), updated = raw & ~exception_bits((unsigned)requested);
    if (updated != raw) write_control(updated);
    return 0;
}
EXPORT int guest_fegetround(void) { return (int)(sse_word(read_control()) & 0x300U); }
EXPORT int guest_fesetround(int mode) {
    if ((unsigned)mode & ~0x300U) return 1;
    (void)change_control((unsigned)mode, 0x300U);
    return 0;
}
/* fenv_t＝{控制字, 狀態}，都是抽象值。 */
typedef struct { unsigned control, status; } FloatEnvironment;
EXPORT int guest_fegetenv(FloatEnvironment *environment) {
    const unsigned raw = read_control();
    if (!environment) return 1;
    *(volatile unsigned *)&environment->control = sse_word(raw);
    *(volatile unsigned *)&environment->status = exception_word(raw) & crt_status_all;
    return 0;
}
EXPORT int guest_fesetenv(const FloatEnvironment *environment) {
    if (!environment) return 1;
    const unsigned control = *(const volatile unsigned *)&environment->control, status = *(const volatile unsigned *)&environment->status;
    const unsigned raw = read_control();
    const unsigned updated = (update_sse(raw, control, crt_control_sse, 0) & ~63U) | exception_bits(status);
    if (updated != raw) write_control(updated);
    return 0;
}
/* 保存環境後清除旗標並遮罩全部例外。 */
EXPORT int guest_feholdexcept(FloatEnvironment *environment) {
    if (guest_fegetenv(environment)) return 1;
    const unsigned raw = read_control(), updated = update_sse(raw, crt_status_all, crt_status_all, 0) & ~63U;
    if (updated != raw) write_control(updated);
    return 0;
}
