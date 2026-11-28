#define EXPORT extern "C" __declspec(dllexport)
#if defined(__i386__)
#define MEMBER __attribute__((thiscall))
#else
#define MEMBER
#endif
#include "guest_msvcp_numeric_dispatch.inc"
#include "guest_msvcp_numpunct.inc"
using Wide = unsigned short;
#include "guest_msvcp_output_iterator.hpp"
#include "guest_msvcp_time_put_range.inc"
#include "guest_msvcp_time_get_range.inc"
#include "guest_msvcp_time_integer.inc"
#include "guest_msvcp_num_integer.inc"
#include "guest_msvcp_num_iput.inc"
#include "guest_msvcp_num_fput.inc"
#include "guest_msvcp_num_float_field.inc"
EXPORT FacetObject* __cdecl lookup_num_punct(unsigned ver,unsigned kind,unsigned char* ios){
    NumericOutput f;f.version=ver;f.kind=kind;f.ios=ios;
    return output_punct(f,true);
}
#include "guest_msvcp_time_components.inc"
#include "guest_msvcp_time_date.inc"
#include "guest_msvcp_time_specifier.inc"

// LC_TIME 查詢及既有 facet 只讀客體記憶體。需要建立 facet 時再進入該 CRT 的宿主服務。
using TimeCategory=__SIZE_TYPE__;
EXPORT TimeCategory __cdecl time_category60(){return 5;}
EXPORT __attribute__((section(".rdata"))) __UINTPTR_TYPE__ const volatile time_category_hosts[2][11][3]{};
EXPORT __attribute__((section(".rdata"))) __UINTPTR_TYPE__ const volatile time_format_hosts[11][3]{};
#define CATEGORY_ONE(tag,dir,row,unit) \
    EXPORT TimeCategory __cdecl tag##row##unit(void** cell){ \
        if(!cell || *cell)return 5; \
        using Create=TimeCategory (__cdecl *)(void**); \
        return reinterpret_cast<Create>(time_category_hosts[dir][row][unit])(cell); \
    }
#define CATEGORY_TWO(tag,dir,row,unit) \
    EXPORT TimeCategory __cdecl tag##row##unit(void** cell,const void* locale){ \
        if(!cell || *cell)return 5; \
        using Create=TimeCategory (__cdecl *)(void**,const void*); \
        return reinterpret_cast<Create>(time_category_hosts[dir][row][unit])(cell,locale); \
    }
#define CATEGORIES(fn,row,unit) fn(tc,0,row,unit) fn(pc,1,row,unit)
#define CATEGORY_SET(fn,row) CATEGORIES(fn,row,0) CATEGORIES(fn,row,1) CATEGORIES(fn,row,2)
#ifdef __i386__
CATEGORY_SET(CATEGORY_ONE,1)
CATEGORY_SET(CATEGORY_ONE,2)
#endif
CATEGORY_SET(CATEGORY_ONE,3)
CATEGORY_SET(CATEGORY_TWO,4)
CATEGORY_SET(CATEGORY_TWO,5)
CATEGORY_SET(CATEGORY_TWO,6)
CATEGORY_SET(CATEGORY_TWO,7)
CATEGORY_SET(CATEGORY_TWO,8)
CATEGORY_SET(CATEGORY_TWO,9)
CATEGORY_SET(CATEGORY_TWO,10)
#undef CATEGORY_SET
#undef CATEGORIES
#undef CATEGORY_TWO
#undef CATEGORY_ONE
#include "guest_msvcp_time_put_field.inc"
