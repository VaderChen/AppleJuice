#pragma once

/* HandlerType、CatchableType 與 ThrowInfo 的屬性位元依客體 ABI 解讀。 */
static inline int crt_catch_oom(unsigned bank, unsigned handler, unsigned conversion) {
    return (bank == 4 || bank == 5) && (handler & 0x80) && (conversion & 0x10);
}

static inline int crt_catch_qualifiers(unsigned handler, unsigned conversion,
                                       unsigned thrown, int win64) {
    if ((conversion & 2) && !(handler & 8)) return 0;
    return !((win64 ? 7u : 3u) & thrown & ~handler);
}
