#pragma once
/* 每個 CRT 各有程序指標格；TEB 的前兩格指向目前可公開的指標格，第三格供私有 C locale。 */
#define CRT_CTYPE_X86_VIEW 0x3e80U
#define CRT_CTYPE_X64_VIEW 0x4e40U
#define CRT_CTYPE_WIDE_ARRAY 0x400U
#define CRT_CTYPE_BOOT_CELLS 0x640U
static inline unsigned crt_ctype_view_offset(unsigned unit,unsigned owner) {
    return (unit==4?CRT_CTYPE_X86_VIEW:CRT_CTYPE_X64_VIEW)+3*unit*owner;
}
static inline unsigned crt_ctype_boot_cell(unsigned owner,unsigned wide) {
    if(!owner)return wide?0x320U:136U;
    return CRT_CTYPE_BOOT_CELLS+16*owner+8*wide;
}
