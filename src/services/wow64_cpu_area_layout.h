// Win64 客體的 CPU 保留區。每列依序為映像架構、對齊、內容空間、旗標偏移及架構旗標。
// i386 的延伸區包含 64 位元組標頭及 256 位元組 YMM 高半部，legacy FXSAVE 已在 CONTEXT 內。
#pragma once
#define WOW_CONTEXT_EX_BYTES 32
#define WOW_XSTATE_BYTES 320
#define WOW_CPU_AREA_TLS_SLOT 1
#define WOW_CPU_LAYOUTS(X) \
    X(0x014c,4,(0x2cc+WOW_CONTEXT_EX_BYTES+63+WOW_XSTATE_BYTES),0,0x10040) \
    X(0x8664,16,(0x4d0+WOW_CONTEXT_EX_BYTES+15),0x30,0x100000) \
    X(0x01c4,8,0x1a0,0,0x200000) \
    X(0xaa64,16,(0x390+WOW_CONTEXT_EX_BYTES+15),0,0x400000)
