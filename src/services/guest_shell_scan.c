#include "shell_string_scan.h"
#include "guest_spoolss_pack_strings.inc"
#include "guest_shell_number.inc"

/* ANSI 解碼與非 ASCII 的語系比較走同名宿主服務。這些匯入僅繫結慢路徑。 */
#define ENTRY __declspec(dllexport)
#define HOST __declspec(dllimport)
#define CALL __stdcall
typedef ShellScanAddress Address;

static unsigned read_unit(void *context, Address address, unsigned unit) {
    (void)context;
    return unit == 1 ? *(const unsigned char *)address : *(const unsigned short *)address;
}
#define FIND_FIRST(name, unit, fold) \
    HOST void *CALL name(const void *, unsigned short); \
    ENTRY void *CALL Scan##name(const void *start, unsigned short needle) { \
        Address result; \
        if (shell_scan_char(0, read_unit, (Address)start, 0, needle, unit, 0, fold, &result)) return (void *)result; \
        return name(start, needle); \
    }
#define FIND_LAST(name, unit, fold) \
    HOST void *CALL name(const void *, const void *, unsigned short); \
    ENTRY void *CALL Scan##name(const void *start, const void *end, unsigned short needle) { \
        Address result; \
        if (shell_scan_char(0, read_unit, (Address)start, (Address)end, needle, unit, 1, fold, &result)) return (void *)result; \
        return name(start, end, needle); \
    }
#define CSPN(name, unit, fold) \
    HOST int CALL name(const void *, const void *); \
    ENTRY int CALL Scan##name(const void *start, const void *reject) { \
        Address result; \
        if (shell_scan_cspn(0, read_unit, (Address)start, (Address)reject, unit, fold, &result)) return (int)result; \
        return name(start, reject); \
    }
FIND_FIRST(StrChrA,1,0)     FIND_FIRST(StrChrIA,1,1)     FIND_FIRST(StrChrIW,2,1)
FIND_LAST(StrRChrA,1,0)     FIND_LAST(StrRChrIA,1,1)     FIND_LAST(StrRChrIW,2,1)
CSPN(StrCSpnA,1,0)          CSPN(StrCSpnIA,1,1)          CSPN(StrCSpnIW,2,1)

ENTRY void *CALL ScanStrChrW(const void *start, unsigned short needle) {
    Address result;
    shell_scan_char(0, read_unit, (Address)start, 0, needle, 2, 0, 0, &result);
    return (void *)result;
}
ENTRY void *CALL ScanStrRChrW(const void *start, const void *end, unsigned short needle) {
    Address result;
    shell_scan_char(0, read_unit, (Address)start, (Address)end, needle, 2, 1, 0, &result);
    return (void *)result;
}
ENTRY int CALL ScanStrCSpnW(const void *start, const void *reject) {
    Address result;
    shell_scan_cspn(0, read_unit, (Address)start, (Address)reject, 2, 0, &result);
    return (int)result;
}
ENTRY int CALL ScanStrToIntA(const void *text) {return (int)shell_decimal(0,read_unit,(Address)text,1);}
ENTRY int CALL ScanStrToIntW(const void *text) {return (int)shell_decimal(0,read_unit,(Address)text,2);}

#include "guest_pdh_path_parse.inc"
