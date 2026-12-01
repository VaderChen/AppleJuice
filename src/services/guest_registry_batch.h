#pragma once
#include <stdint.h>

/* 內建客體函式庫與虛擬登錄服務共用的資料格式。每欄為一個客體指標寬度。 */
enum { AjRegSetValue=1, AjRegDeleteValue, AjRegDeleteTree, AjRegChangeFields=7 };
typedef struct {
    uintptr_t operation,root,subkey,name,type,data,bytes;
} AjRegistryChange;
