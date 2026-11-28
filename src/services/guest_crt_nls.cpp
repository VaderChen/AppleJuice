// 各版 CRT 的 cdecl 入口共用客體字串掃描、碼頁及 Windows NLS 服務。
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define EXPORT extern "C" __declspec(dllexport)
extern "C" __declspec(dllimport) unsigned __cdecl ___lc_codepage_func();

namespace {
// 舊版 _locale_t 的第一個指標是 threadlocinfo，開頭兩個欄位大小在兩種 ABI 相同。
struct LocaleInfo { int references; unsigned code_page; };
struct Locale { const LocaleInfo* info; };
unsigned code_page(const Locale* locale,unsigned requested) {
    if (requested) return requested;
    return locale ? locale->info->code_page : ___lc_codepage_func();
}
struct Region {
    LCID id;
    LPCWSTR name;
    bool named;
    int compare(DWORD flags,LPCWSTR left,int nl,LPCWSTR right,int nr) const {
        return named ? CompareStringEx(name,flags,left,nl,right,nr,nullptr,nullptr,0)
                     : CompareStringW(id,flags,left,nl,right,nr);
    }
    int map(DWORD flags,LPCWSTR src,int n,LPWSTR dst,int capacity) const {
        return named ? LCMapStringEx(name,flags,src,n,dst,capacity,nullptr,nullptr,0)
                     : LCMapStringW(id,flags,src,n,dst,capacity);
    }
};
Region numbered(LCID id) { return {id,nullptr,false}; }
Region named(LPCWSTR name) { return {0,name,true}; }

template<class Char>
int bounded(const Char* text,int count,bool include_nul=false) {
    if (!text || count<=0) return count;
    int i=0;
    while (i<count && text[i]) ++i;
    return i+(include_nul && i<count ? 1 : 0);
}
int error(DWORD code) {
    SetLastError(code);
    return 0;
}
int order(int left,int right) {
    if (left==right) return CSTR_EQUAL;
    return left<right ? CSTR_LESS_THAN : CSTR_GREATER_THAN;
}
int compare_w(Region region,DWORD flags,LPCWSTR left,int nl,LPCWSTR right,int nr) {
    nl=bounded(left,nl);
    nr=bounded(right,nr);
    if (!nl || !nr) return order(nl,nr);
    return region.compare(flags,left,nl,right,nr);
}

class WideBuffer {
    WCHAR local[64];
    WCHAR* heap{};
public:
    WCHAR* data() { return heap ? heap : local; }
    bool reserve(int count) {
        if (count<=64) return true;
        heap=static_cast<WCHAR*>(LocalAlloc(LMEM_FIXED,static_cast<SIZE_T>(count)*sizeof(WCHAR)));
        if (!heap) SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return heap!=nullptr;
    }
    ~WideBuffer() {
        if (heap) {
            const DWORD status=GetLastError();
            LocalFree(heap);
            SetLastError(status);
        }
    }
};
int decode(WideBuffer& result,unsigned page,bool strict,LPCSTR input,int count) {
    const DWORD flags=strict ? MB_ERR_INVALID_CHARS : 0;
    const int units=MultiByteToWideChar(page,flags,input,count,nullptr,0);
    if (!units || !result.reserve(units)) return 0;
    return MultiByteToWideChar(page,flags,input,count,result.data(),units);
}
int compare_a(Region region,const Locale* locale,DWORD flags,LPCSTR left,int nl,
              LPCSTR right,int nr,unsigned page) {
    if (nl < -1 || nr < -1) return 0;
    nl=bounded(left,nl);
    nr=bounded(right,nr);
    page=code_page(locale,page);
    if (!nl || !nr) {
        if (nl==nr) return CSTR_EQUAL;
        const int count=nl ? nl : nr;
        const char* text=nl ? left : right;
        if (!text) return error(ERROR_INVALID_PARAMETER);
        if (count==1) {
            // DBCS 的單獨前導位元組與空序列在此 CRT 邊界比較為相等。
            CPINFO info;
            if (!GetCPInfo(page,&info)) return 0;
            const auto first=static_cast<BYTE>(*text);
            for (unsigned i=0; i+1<sizeof(info.LeadByte) && info.LeadByte[i]; i+=2)
                if (first>=info.LeadByte[i] && first<=info.LeadByte[i+1]) return CSTR_EQUAL;
        }
        if (count==-1 && !*text) return CSTR_EQUAL;
        return nl ? CSTR_GREATER_THAN : CSTR_LESS_THAN;
    }
    WideBuffer a,b;
    const int la=decode(a,page,true,left,nl);
    if (!la) return 0;
    const int lb=decode(b,page,true,right,nr);
    if (!lb) return 0;
    return region.compare(flags,a.data(),nl==-1 ? -1 : la,b.data(),nr==-1 ? -1 : lb);
}

int map_a(Region region,const Locale* locale,bool include_nul,DWORD flags,LPCSTR src,int n,
          LPSTR dst,int capacity,unsigned page,BOOL strict) {
    if (!src || n < -1 || capacity<0 || (capacity && !dst))
        return error(ERROR_INVALID_PARAMETER);
    page=code_page(locale,page);
    WideBuffer input;
    const int count=decode(input,page,strict!=FALSE,src,bounded(src,n,include_nul));
    if (!count) return 0;
    // 負長度包含終止字元。排序鍵的容量及回傳值都是位元組。
    const int length=n==-1 ? -1 : count;
    if (flags&LCMAP_SORTKEY)
        return region.map(flags,input.data(),length,reinterpret_cast<LPWSTR>(dst),capacity);
    const int units=region.map(flags,input.data(),length,nullptr,0);
    WideBuffer mapped;
    if (!units || !mapped.reserve(units)) return 0;
    const int written=region.map(flags,input.data(),length,mapped.data(),units);
    if (!written) return 0;
    const int bytes=WideCharToMultiByte(page,0,mapped.data(),written,nullptr,0,nullptr,nullptr);
    if (!bytes || !capacity) return bytes;
    if (bytes>capacity) return error(ERROR_INSUFFICIENT_BUFFER);
    return WideCharToMultiByte(page,0,mapped.data(),written,dst,capacity,nullptr,nullptr);
}
}

EXPORT int __cdecl lcid_compare_w(LCID id,DWORD f,LPCWSTR a,int na,LPCWSTR b,int nb) {
    return compare_w(numbered(id),f,a,na,b,nb);
}
EXPORT int __cdecl context_compare_w(const Locale*,LCID id,DWORD f,LPCWSTR a,int na,LPCWSTR b,int nb) {
    return lcid_compare_w(id,f,a,na,b,nb);
}
EXPORT int __cdecl named_compare_w(LPCWSTR reg,DWORD f,LPCWSTR a,int na,LPCWSTR b,int nb) {
    return compare_w(named(reg),f,a,na,b,nb);
}
EXPORT int __cdecl system_compare_a(LCID id,DWORD f,LPCSTR a,int na,LPCSTR b,int nb) {
    return CompareStringA(id,f,a,bounded(a,na),b,bounded(b,nb));
}
EXPORT int __cdecl lcid_compare_a(LCID id,DWORD f,LPCSTR a,int na,LPCSTR b,int nb,unsigned page) {
    return compare_a(numbered(id),nullptr,f,a,na,b,nb,page);
}
EXPORT int __cdecl context_compare_a(const Locale* loc,LCID id,DWORD f,LPCSTR a,int na,LPCSTR b,int nb,unsigned page) {
    return compare_a(numbered(id),loc,f,a,na,b,nb,page);
}
EXPORT int __cdecl named_compare_a(LPCWSTR reg,DWORD f,LPCSTR a,int na,LPCSTR b,int nb,unsigned page) {
    return compare_a(named(reg),nullptr,f,a,na,b,nb,page);
}
EXPORT int __cdecl context_named_compare_a(const Locale* loc,LPCWSTR reg,DWORD f,LPCSTR a,int na,LPCSTR b,int nb,unsigned page) {
    return compare_a(named(reg),loc,f,a,na,b,nb,page);
}
EXPORT int __cdecl lcid_map_w(LCID id,DWORD f,LPCWSTR src,int n,LPWSTR dst,int capacity) {
    return numbered(id).map(f,src,bounded(src,n),dst,capacity);
}
EXPORT int __cdecl context_map_w(const Locale*,LCID id,DWORD f,LPCWSTR src,int n,LPWSTR dst,int capacity) {
    return lcid_map_w(id,f,src,n,dst,capacity);
}
EXPORT int __cdecl named_map_w(LPCWSTR reg,DWORD f,LPCWSTR src,int n,LPWSTR dst,int capacity) {
    return named(reg).map(f,src,bounded(src,n),dst,capacity);
}
EXPORT int __cdecl lcid_map_a(LCID id,DWORD f,LPCSTR src,int n,LPSTR dst,int cap,unsigned page,BOOL strict) {
    return map_a(numbered(id),nullptr,false,f,src,n,dst,cap,page,strict);
}
EXPORT int __cdecl context_map_a(const Locale* loc,LCID id,DWORD f,LPCSTR src,int n,LPSTR dst,int cap,unsigned page,BOOL strict) {
    return map_a(numbered(id),loc,true,f,src,n,dst,cap,page,strict);
}
EXPORT int __cdecl named_map_a(LPCWSTR reg,DWORD f,LPCSTR src,int n,LPSTR dst,int cap,unsigned page,BOOL strict) {
    return map_a(named(reg),nullptr,true,f,src,n,dst,cap,page,strict);
}
EXPORT int __cdecl context_named_map_a(const Locale* loc,LPCWSTR reg,DWORD f,LPCSTR src,int n,LPSTR dst,int cap,unsigned page,BOOL strict) {
    return map_a(named(reg),loc,true,f,src,n,dst,cap,page,strict);
}
EXPORT int __cdecl lcid_info(LCID id,LCTYPE type,LPWSTR dst,int cap) {
    return GetLocaleInfoW(id,type,dst,cap);
}
EXPORT int __cdecl context_info(const Locale*,LCID id,LCTYPE type,LPWSTR dst,int cap) {
    return lcid_info(id,type,dst,cap);
}
EXPORT int __cdecl lcid_type(DWORD type,LPCWSTR s,int n,LPWORD dst) {
    return GetStringTypeW(type,s,n,dst);
}
EXPORT int __cdecl context_type(const Locale*,DWORD type,LPCWSTR s,int n,LPWORD dst) {
    return lcid_type(type,s,n,dst);
}
