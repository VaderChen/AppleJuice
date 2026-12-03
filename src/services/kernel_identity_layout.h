#pragma once
/* 借出的客體核心物件以 DISPATCHER_HEADER 開頭，後方私有欄位由常駐常式與宿主共用。 */
#define KI_ID             0x20
#define KI_SESSION        0x24
#define KI_PARENT         0x28
#define KI_PEB            0x30
#define KI_IMAGE_BASE     0x38
#define KI_CREATE_TIME    0x40
#define KI_IMAGE_NAME     0x48
#define KI_PROCESS_BYTES  0x58
#define KI_OWNER          0x28
#define KI_TEB            0x30
#define KI_THREAD_BYTES   0x38
/* 每條執行緒於首次核心查詢時發布，與 CRT、TLS 及 heap cache 的鏡像分開。 */
#define KI_TEB32_THREAD   0x3bb0
#define KI_TEB64_THREAD   0x4bb0
#define KI_IRP32_THREAD   0x50
#define KI_IRP64_THREAD   0x98
#define KI_PEB32_SESSION  0x1d4
#define KI_PEB64_SESSION  0x2c0
#define KI_INTERACTIVE_SESSION 1
