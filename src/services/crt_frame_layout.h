#pragma once
/* fiber 例外儲存區開頭三個指標寬的格位依序為公開的 record、context、
   processing_throw。各 CRT 的框架、目前例外與計數接在後方。 */
#define CRT_FRAME_BANK_COUNT 10
#define CRT_FRAME_UCRT_BANK 5
#define CRT_FRAME_EXCEPTION_SLOTS 3
#define CRT_FRAME_BANK_SLOTS 9
#define CRT_FRAME_TERMINATE 7
#define CRT_FRAME_UNEXPECTED 8
#define CRT_FRAME_HEAD 0
#define CRT_FRAME_ACTIVE 1
#define CRT_FRAME_RECORD 2
#define CRT_FRAME_CONTEXT 3
#define CRT_FRAME_PROCESSING 4
#define CRT_FRAME_IMAGE_BASE 5
#define CRT_FRAME_THROW_IMAGE_BASE 6
#define CRT_FRAME_TOTAL_SLOTS (CRT_FRAME_EXCEPTION_SLOTS + CRT_FRAME_BANK_COUNT*CRT_FRAME_BANK_SLOTS + 1)
#define CRT_FRAME_VIEW32 0x3cf0
#define CRT_FRAME_VIEW64 0x4cf0
/* 每個舊 CRT 的轉譯器依框架表的 bank 編號置於同一執行緒的 TEB，切換 fiber 時保留。 */
#define CRT_SE_TRANSLATOR32 (CRT_FRAME_VIEW32 + 4)
#define CRT_SE_TRANSLATOR64 (CRT_FRAME_VIEW64 + 8)
