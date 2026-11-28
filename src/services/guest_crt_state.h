#pragma once
/* TLS 擴充槽佔滿 0x2000–0x4000；CRT 私有頁接在其後，與 FLS／例外資料分離。
 * 分類與大小寫表複製到穩定的執行緒地址：另一執行緒 setlocale 釋放舊物件時，
 * 已載入暫存器的表格指標仍有效。只在執行緒建立及 locale 改變時更新。 */
#define GUEST_CRT_TEB_SIZE 0x5000
#define GUEST_CRT_STATE_OFFSET 0x4000
#define GUEST_CRT_TABLE_OFFSET 0x4100
#define GUEST_CRT_ERRNO_OFFSET 0x4ff0
#define GUEST_CRT_CTYPE_CP_OFFSET 40
/* 在各架構的 CRT 多位元組檢視三個指標後保存 LC_TIME 日期順序。 */
#define GUEST_CRT_X86_DATE_ORDER_OFFSET 0x380c
#define GUEST_CRT_X64_DATE_ORDER_OFFSET 0x4518
/* VC6～VC10 的 LC_COLLATE、LC_CTYPE 各以一個對齊的 64 位元值發布。 */
#define GUEST_CRT_X86_COLLVEC_OFFSET 0x3810
#define GUEST_CRT_X86_CVTVEC_OFFSET  0x3818
#define GUEST_CRT_X64_COLLVEC_OFFSET 0x4520
#define GUEST_CRT_X64_CVTVEC_OFFSET  0x4528
/* 目前 LC_CTYPE 的唯讀用途轉碼快照，在程序中每個碼頁共用一份，零表示 C。 */
#define GUEST_CRT_X86_CVTVEC_PTR 0x3a20
#define GUEST_CRT_X64_CVTVEC_PTR 0x4530
/* 主執行緒與新執行緒的錯誤格位配置不同，透過 TEB 取目前格位。 */
#define GUEST_CRT_X86_ERRNO_PTR 0x3a24
#define GUEST_CRT_DOSERRNO_DELTA 4
#ifndef __ASSEMBLER__
typedef struct GuestCrtThreadState {
    unsigned long long errno_address;
    unsigned long long locale_address;
    unsigned long long ctype_address;
    unsigned long long lower_address;
    unsigned long long upper_address;
    unsigned ctype_codepage;
    unsigned numeric_codepage;
    unsigned long long mb_cur_max_address;
} GuestCrtThreadState;
#endif
