#include "crt_output_format.h"
// MSVC 的 double 與 long double 在客體 ABI 中均為 binary64。格式選項與欄位處理由原版號的常式承接。
EXPORT __attribute__((section(".rdata"))) const volatile Address float_fields[7][3]{};
EXPORT __attribute__((section(".rdata"))) const volatile Address float_formatters[7][2]{};
EXPORT __attribute__((section(".rdata"))) const volatile Address float_printf{};
namespace {
static int print_float(char* out,Size capacity,unsigned row,const char* format,...){
    const auto setting=reinterpret_cast<volatile const unsigned*>(float_formatters[row][1]);
    // VC7 與 VC7.1 採固定三位指數。其餘版本沿用該 CRT 的 _set_output_format 狀態。
    const unsigned options=x64arm_crt_output_options(setting?*setting:0);
    using Print=int (__cdecl *)(unsigned long long,char*,Size,const char*,void*,__builtin_va_list);
    __builtin_va_list args;
    __builtin_va_start(args,format);
    const int n=reinterpret_cast<Print>(float_printf)(options,out,capacity,format,nullptr,args);
    __builtin_va_end(args);
    return n;
}
struct FloatDigits {
    char text[384]; // 最大 binary64 定點整數 309 位，另留符號、小數點與 36 位小數。
    Size before,after,trailing,length;
};
static __attribute__((noinline)) bool convert_float(FloatDigits& d,unsigned ver,unsigned row,const void* self,
        unsigned char* ios,double value,bool extended){
    const x64arm::msvcp_ios::Layout layout{sizeof(void*),ver};
    const unsigned flags=*reinterpret_cast<const unsigned*>(ios+layout.flags());
    const auto at=ios+layout.precision();
    const long long precision=layout.count_bytes()==4?*reinterpret_cast<int*>(at):*reinterpret_cast<long long*>(at);
    const auto requested=precision<=0 && !(flags&0x2000U)?6:precision;
    const int digits=requested>36?36:static_cast<int>(requested);
    // 負精度由 printf 的 * 語義解讀。以無號差值保留各版 streamsize 轉 size_t 的規則。
    d.trailing=static_cast<Size>(requested)-static_cast<Size>(digits);
    d.before=d.after=0;
    if(ver>60 && (flags&0x3000)==0x2000 && (ver<90 || extended || value*0.5!=value)){
        const bool negative=value<0;
        if(negative)value=-value;
        while(value>=1e35 && d.before<5000){value/=1e10;d.before+=10;}
        if(value>0)while(value<=1e-35 && d.trailing>=10 && d.after<5000){value*=1e10;d.after+=10;d.trailing-=10;}
        if(negative)value=-value;
    }
    char format[12];
    const char length=extended?'L':0;
    if(ver<=70){
        using Fmt=char* (__cdecl *)(char*,char,unsigned);
        reinterpret_cast<Fmt>(float_formatters[row][0])(format,length,flags);
    }else{
        using Fmt=char* (__cdecl *)(const void*,char*,char,unsigned);
        reinterpret_cast<Fmt>(float_formatters[row][0])(self,format,length,flags);
    }
    const int n=print_float(d.text,sizeof(d.text),row,format,digits,value);
    if(n<0 || static_cast<Size>(n)>=sizeof(d.text))return false;
    d.length=static_cast<Size>(n);return true;
}
template<unsigned Ver,unsigned Kind,class It,class Unit>
static __attribute__((noinline)) It* put_float_value(const void* self,It* out,It dest,unsigned char* ios,Unit fill,
                                                      double value,bool extended){
    constexpr unsigned row=Profile<Ver>::index;
    FloatDigits d;
    if(!convert_float(d,Ver,row,self,ios,value,extended)){dest.failed=1;*out=dest;return out;}
    const Address field=float_fields[row][Kind];
    if constexpr(Ver==60){
        using Fn=It* (__cdecl *)(It*,It,void*,Unit,const char*,Size,Size);
        return reinterpret_cast<Fn>(field)(out,dest,ios,fill,d.text,d.trailing,d.length);
    }else if constexpr(Ver==70){
        using Fn=It* (__cdecl *)(It*,It,void*,Unit,const char*,Size,Size,Size,Size);
        return reinterpret_cast<Fn>(field)(out,dest,ios,fill,d.text,d.before,d.after,d.trailing,d.length);
    }else{
        using Fn=It* (__cdecl *)(const void*,It*,It,void*,Unit,const char*,Size,Size,Size,Size);
        return reinterpret_cast<Fn>(field)(self,out,dest,ios,fill,d.text,d.before,d.after,d.trailing,d.length);
    }
}
}
#define FLOAT_ENTRY(ver,k,I,U,slot) \
    EXPORT I* MEMBER npbase##ver##_##k##_##slot(const void* self,I* out,I dest,unsigned char* ios,U fill,double value){ \
        return put_float_value<ver,k>(self,out,dest,ios,fill,value,slot==2); }
#define FLOAT_PAIR(v,k,I,U) FLOAT_ENTRY(v,k,I,U,2) FLOAT_ENTRY(v,k,I,U,3)
#define FLOAT_SET(v,I) FLOAT_PAIR(v,0,I,unsigned char) FLOAT_PAIR(v,1,I,Wide) FLOAT_PAIR(v,2,I,Wide)
FLOAT_PAIR(60,0,NumDest,unsigned char) FLOAT_PAIR(60,1,NumDest,Wide)
#ifdef __i386__
FLOAT_SET(70,NumDest) FLOAT_SET(71,NumDest)
#endif
FLOAT_SET(80,NumDest80) FLOAT_SET(90,NumDest) FLOAT_SET(100,NumDest) FLOAT_SET(110,NumDest)
