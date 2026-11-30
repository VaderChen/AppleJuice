// 時區資料取自客體 ICU 服務；結構與字串皆由呼叫程序的 CRT 配置。
#include <float.h>
#include <limits.h>

#define ICU_IMPORT __declspec(dllimport) __cdecl
typedef int32_t IcuStatus;
void ICU_IMPORT ucal_close(void*);
void* ICU_IMPORT ucal_open(const WCHAR*, int32_t, const char*, int, IcuStatus*);
void ICU_IMPORT ucal_setMillis(void*, double, IcuStatus*);
int32_t ICU_IMPORT ucal_get(const void*, int, IcuStatus*);
int8_t ICU_IMPORT ucal_getTimeZoneTransitionDate(const void*, int, double*, IcuStatus*);
int32_t ICU_IMPORT ucal_getTimeZoneDisplayName(const void*, int, const char*, WCHAR*, int32_t, IcuStatus*);
int32_t ICU_IMPORT ucal_getDefaultTimeZone(WCHAR*, int32_t, IcuStatus*);
int32_t ICU_IMPORT ucal_getCanonicalTimeZoneID(const WCHAR*, int32_t, WCHAR*, int32_t, int8_t*, IcuStatus*);
const char* ICU_IMPORT ucal_getTZDataVersion(IcuStatus*);
void* ICU_IMPORT ucal_openTimeZoneIDEnumeration(int, const char*, const int32_t*, IcuStatus*);
void ICU_IMPORT uenum_close(void*);
int32_t ICU_IMPORT uenum_count(void*, IcuStatus*);
const WCHAR* ICU_IMPORT uenum_unext(void*, int32_t*, IcuStatus*);

enum ZoneError { zone_ok, zone_win_error, zone_icu_error };
enum { icu_buffer_overflow=15, utc_offset_field=15, dst_offset_field=16,
       next_transition=0, previous_inclusive=3, offset_only=1, offset_and_range=2 };
struct Zones { enum ZoneError error; const char* version; size_t count; char** names; char** links; };
struct CurrentZone { enum ZoneError error; char* name; };
struct ZoneInfo { enum ZoneError error; double begin, end; int32_t offset, save; char* abbreviation; };

static UINT zone_code_page(void) { return AreFileApisANSI() ? GetACP() : GetOEMCP(); }
static char* zone_narrow(const WCHAR* text, int length, enum ZoneError* error) {
    if (!length) return calloc(1,1);
    const UINT page=zone_code_page();
    BOOL used=FALSE;
    BOOL* replaced=page==CP_UTF8 ? NULL : &used;
    const DWORD flags=page==CP_UTF8 ? WC_ERR_INVALID_CHARS : WC_NO_BEST_FIT_CHARS;
    int n=WideCharToMultiByte(page,flags,text,length,NULL,0,NULL,replaced);
    if (!n || used) {
        if (used) SetLastError(ERROR_NO_UNICODE_TRANSLATION);
        *error=zone_win_error;
        return NULL;
    }
    char* out=calloc((size_t)n+1,1);
    if (out && !WideCharToMultiByte(page,flags,text,length,out,n,NULL,replaced)) {
        *error=zone_win_error; free(out); return NULL;
    }
    return out;
}

enum ZoneString { default_zone, canonical_zone, short_standard, short_daylight };
// ICU 字串介面以 UTF-16 單位回報容量；回傳長度不含 NUL。
static WCHAR* zone_string(enum ZoneString query, const void* cal, const WCHAR* id, int id_len,
                          int32_t* length, enum ZoneError* error) {
    int32_t cap=64;
    for (;;) {
        WCHAR* out=calloc((size_t)cap,sizeof *out);
        if (!out) return NULL;
        IcuStatus status=0;
        switch (query) {
        case default_zone: *length=ucal_getDefaultTimeZone(out,cap,&status); break;
        case canonical_zone: *length=ucal_getCanonicalTimeZoneID(id,id_len,out,cap,NULL,&status); break;
        default: *length=ucal_getTimeZoneDisplayName(cal,query==short_standard?1:3,NULL,out,cap,&status); break;
        }
        if (status<=0 && *length>=0 && *length<cap) return out;
        free(out);
        if ((status<=0 || status==icu_buffer_overflow) && *length>=cap && *length<INT32_MAX) { cap=*length+1; continue; }
        *error=zone_icu_error; return NULL;
    }
}

void WINAPI __std_tzdb_delete_time_zones(struct Zones* z) {
    if (!z) return;
    for (size_t i=0;i<z->count;++i) {
        if(z->names) free(z->names[i]);
        if(z->links) free(z->links[i]);
    }
    free(z->names);free(z->links);free(z);
}
struct Zones* WINAPI __std_tzdb_get_time_zones(void) {
    struct Zones* z=calloc(1,sizeof *z);
    if (!z) return NULL;
    IcuStatus status=0;
    z->version=ucal_getTZDataVersion(&status);
    void* list=ucal_openTimeZoneIDEnumeration(0,NULL,NULL,&status);
    if (status>0 || !list) { z->error=zone_icu_error; return z; }
    int32_t count=uenum_count(list,&status);
    if (status>0 || count<0) { z->error=zone_icu_error; goto failed; }
    z->count=(size_t)count;
    z->names=calloc(z->count,sizeof *z->names);
    z->links=calloc(z->count,sizeof *z->links);
    if (!z->names || !z->links) goto failed;
    for (size_t i=0;i<z->count;++i) {
        int32_t n=0,m=0;
        const WCHAR* id=uenum_unext(list,&n,&status);
        if(status>0 || !id || n<0) { z->error=zone_icu_error; goto failed; }
        z->names[i]=zone_narrow(id,n,&z->error);
        if (!z->names[i]) goto failed;
        WCHAR* target=zone_string(canonical_zone,NULL,id,n,&m,&z->error);
        if (!target) goto failed;
        bool link=m!=n;
        for(int32_t j=0;!link && j<n;++j) link=id[j]!=target[j];
        if (link) z->links[i]=zone_narrow(target,m,&z->error);
        free(target);
        if (link && !z->links[i]) goto failed;
    }
    uenum_close(list);return z;
failed:
    uenum_close(list);
    if(z->error!=zone_ok) return z;
    __std_tzdb_delete_time_zones(z);return NULL;
}

void WINAPI __std_tzdb_delete_current_zone(struct CurrentZone* z) {
    if (z) { free(z->name);free(z); }
}
struct CurrentZone* WINAPI __std_tzdb_get_current_zone(void) {
    struct CurrentZone* z=calloc(1,sizeof *z);
    if (!z) return NULL;
    int32_t n=0;
    WCHAR* name=zone_string(default_zone,NULL,NULL,0,&n,&z->error);
    if(name) { z->name=zone_narrow(name,n,&z->error);free(name); }
    if(!z->name && !z->error) { free(z);return NULL; }
    return z;
}
void WINAPI __std_tzdb_delete_sys_info(struct ZoneInfo* z) {
    if (z) { free(z->abbreviation);free(z); }
}
struct ZoneInfo* WINAPI __std_tzdb_get_sys_info(const char* id,size_t length,double epoch_ms) {
    struct ZoneInfo* z=calloc(1,sizeof *z);
    if (!z) return NULL;
    if (!id || length>=INT_MAX) { SetLastError(ERROR_INVALID_PARAMETER);z->error=zone_win_error;return z; }
    const unsigned mode=(unsigned char)id[length];
    const UINT cp=zone_code_page();
    int units=MultiByteToWideChar(cp,MB_ERR_INVALID_CHARS,id,(int)length,NULL,0);
    if (!units) { z->error=zone_win_error;return z; }
    WCHAR* name=calloc((size_t)units+1,sizeof *name);
    if (!name) { free(z);return NULL; }
    if (!MultiByteToWideChar(cp,MB_ERR_INVALID_CHARS,id,(int)length,name,units)) {
        free(name); z->error=zone_win_error; return z;
    }
    IcuStatus status=0;
    void* cal=ucal_open(name,units,NULL,0,&status);
    free(name);
    if (!cal || status>0) { z->error=zone_icu_error;return z; }
    ucal_setMillis(cal,epoch_ms,&status);
    z->save=ucal_get(cal,dst_offset_field,&status);
    z->offset=ucal_get(cal,utc_offset_field,&status)+z->save;
    if (status<=0 && mode!=offset_only) {
        if (!ucal_getTimeZoneTransitionDate(cal,previous_inclusive,&z->begin,&status)) z->begin=-DBL_MAX;
        if (!ucal_getTimeZoneTransitionDate(cal,next_transition,&z->end,&status)) z->end=DBL_MAX;
    }
    if(status>0) z->error=zone_icu_error;
    else if(mode!=offset_only && mode!=offset_and_range) {
        int32_t n=0;
        WCHAR* text=zone_string(z->save?short_daylight:short_standard,cal,NULL,0,&n,&z->error);
        if(text) {
            z->abbreviation=zone_narrow(text,n,&z->error);free(text);
            if(!z->abbreviation) {
                unsigned minutes=(unsigned)(z->offset<0?-z->offset:z->offset)/60000;
                char* digits=calloc(6,1);
                if(digits) {
                    digits[0]=z->offset<0?'-':'+';
                    digits[1]='0'+minutes/600;digits[2]='0'+minutes/60%10;
                    if(minutes%60) { digits[3]='0'+minutes%60/10;digits[4]='0'+minutes%10; }
                }
                z->abbreviation=digits;z->error=zone_ok;
            }
        }
        if (!z->abbreviation && !z->error) { free(z);z=NULL; }
    }
    ucal_close(cal);return z;
}

// 舊版 chrono 以虛擬 Windows 登錄中的 12 位元組記錄補充內建閏秒表。
void* WINAPI __std_tzdb_get_leap_seconds(size_t previous,size_t* current) {
    HKEY key;
    *current=0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,L"SYSTEM\\CurrentControlSet\\Control\\LeapSecondInformation",
                      0,KEY_READ,&key)!=ERROR_SUCCESS) return NULL;
    DWORD size=0;
    LONG status=RegQueryValueExW(key,L"LeapSeconds",NULL,NULL,NULL,&size);
    void* data=NULL;
    if (status==ERROR_SUCCESS || status==ERROR_MORE_DATA) {
        *current=size/12;
        if (*current>previous) {
            data=malloc(size);
            if(data) {
                status=RegQueryValueExW(key,L"LeapSeconds",NULL,NULL,data,&size);
                if(status!=ERROR_SUCCESS || size/12!=*current) {
                    *current=0;
                    if(status==ERROR_SUCCESS)status=ERROR_INVALID_DATA;
                }
            }
        }
    }
    RegCloseKey(key);
    if(status!=ERROR_SUCCESS)SetLastError(status);
    return data;
}
void WINAPI __std_tzdb_delete_leap_seconds(void* data) { free(data); }
