/* Win32 CRT 的 cdecl 入口。每個進位數字共用常駐的大整數除法。 */
__declspec(dllimport) unsigned long long __stdcall RtlExtendedLargeIntegerDivide(unsigned long long,unsigned,unsigned*);
__declspec(dllimport) int __cdecl _set_errno(int);
__declspec(dllimport) void __cdecl _invalid_parameter_noinfo(void);
__declspec(dllimport) int __cdecl _isspace_l(int,__UINTPTR_TYPE__);
__declspec(dllimport) int __cdecl _iswspace_l(unsigned short,__UINTPTR_TYPE__);
#define CRT_PARSE_EXPORT __declspec(dllexport)
#define CRT_PARSE_NAME(name) name
#include "guest_crt_text_integer.h"
#include "guest_crt_integer_text.h"

static void invalid_output(void* buffer,__SIZE_TYPE__ capacity,unsigned wide){
    if(buffer && capacity){
        if(wide)*(unsigned short*)buffer=0;
        else *(unsigned char*)buffer=0;
    }
    _set_errno(22);
    _invalid_parameter_noinfo();
}

#define CRT_INTEGER_TEXT(name,unit,input,bits,sign,wide) \
    __declspec(dllexport) unit* __cdecl name(input value,unit* buffer,int radix){ \
        if(format_integer(value,bits,sign,buffer,65,(unsigned)radix,wide))return buffer; \
        invalid_output(buffer,65,wide);return 0; \
    } \
    __declspec(dllexport) int __cdecl name##_s(input value,unit* buffer,__SIZE_TYPE__ capacity,int radix){ \
        if(format_integer(value,bits,sign,buffer,capacity,(unsigned)radix,wide))return 0; \
        invalid_output(buffer,capacity,wide);return 22; \
    }
#include "crt_integer_text_entries.inc"
#undef CRT_INTEGER_TEXT
