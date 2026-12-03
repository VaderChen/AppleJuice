/* 離線解碼服務與兩種 Windows 客體共用的表頭。所有欄位均為小端序 32 位元。 */
#pragma once
#include <stdint.h>

typedef struct {
    int32_t datalink, snapshot;
    uint32_t extension;
    int32_t swapped, major, minor;
} PcapFileInfo;
