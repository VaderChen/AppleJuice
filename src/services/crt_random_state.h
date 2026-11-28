#pragma once

/* TEB 私有區內每個 CRT 各有一個 32 位元種子。與 1 互斥或，讓新執行緒的零頁自然表示預設種子 1。 */
#define CRT_RANDOM_X86_OFFSET 0x3e40U
#define CRT_RANDOM_X64_OFFSET 0x4e00U
static inline unsigned crt_random_offset(unsigned pointer_bytes,unsigned owner) {
    return (pointer_bytes==4?CRT_RANDOM_X86_OFFSET:CRT_RANDOM_X64_OFFSET)+4*owner;
}
static inline unsigned crt_random_next(unsigned seed) {return seed*214013U+2531011U;}
static inline unsigned crt_random_value(unsigned seed) {return (seed>>16)&32767U;}
