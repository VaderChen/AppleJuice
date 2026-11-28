/* 舊版 CRT 的程序全域設定。msvcr120_app 透過原匯出表轉送 VC12。 */
CRT_FORMAT_PROVIDER(system, "msvcrt.dll", 0)
#define CRT_ALLOCATION_PROVIDER CRT_FORMAT_PROVIDER
#include "crt_allocation_providers.inc"
#undef CRT_ALLOCATION_PROVIDER
