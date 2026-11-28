#include "msvcp_legacy_decimal.h"
EXPORT __attribute__((section(".rdata"))) const volatile Address legacy_decimal_parsers[3]{};

static __attribute__((noinline)) double sto_value(unsigned row,const char* source,char** end,int power){
    // VC7 系列成功時保留 errno。短整數可直接精確轉成 binary64。
    // VC6 的窄字元轉換還會清除呼叫執行緒的 errno，統一交給其 CRT。
    if(row && source){
        const char* cursor=source;
        const bool negative=*cursor=='-';
        if(negative || *cursor=='+')++cursor;
        const char* first=cursor;
        unsigned value=0;
        while(cursor-first<9 && *cursor>='0' && *cursor<='9')
            value=value*10+static_cast<unsigned>(*cursor++-'0');
        if(first!=cursor && !*cursor){
            if(end)*end=const_cast<char*>(cursor);
            return legacy_decimal_scale(negative?-static_cast<double>(value):value,power);
        }
    }
    using Parser=double (__cdecl *)(const char*,char**);
    const auto value=reinterpret_cast<Parser>(legacy_decimal_parsers[row])(source,end);
    return legacy_decimal_scale(value,power);
}
#define STO(ver,row) \
    EXPORT double __cdecl sto##ver##d(const char* s,char** end,int power){return sto_value(row,s,end,power);} \
    EXPORT float __cdecl sto##ver##f(const char* s,char** end,int power){volatile float value=static_cast<float>(sto_value(row,s,end,power));return value;}
STO(60,0)
#ifdef __i386__
STO(70,1)
STO(71,2)
#endif
#undef STO
