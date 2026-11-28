// 將詞法分析留在客體；非 ASCII 字元使用該 CRT 的語系，長尾數才交由宿主轉換。
#include "msvcp_integer_conversion.hpp"
namespace sto_field {
using Address=__UINTPTR_TYPE__;
EXPORT __attribute__((section(".rdata"))) const volatile Address sto_field_services[5]{};
enum Kind { Invalid, Decimal, Hex, Infinity, Nan, Minus=8 };
enum Inquiry { Space, Alnum, Radix };
static unsigned inquire(unsigned version,unsigned width,unsigned unit,Inquiry op){
    using Function=unsigned (__cdecl *)(unsigned,unsigned,unsigned,unsigned);
    return reinterpret_cast<Function>(sto_field_services[0])(version,width,unit,op);
}
static unsigned digit(unsigned c){
    if(c>='0' && c<='9')return c-'0';
    c|=32;
    return c>='a' && c<='f'?10+c-'a':16;
}
template<class C> bool word(const C* p,const char* literal){
    while(*literal)if((*p++|32)!=static_cast<unsigned>(*literal++))return false;
    return true;
}
template<class C> int prefix(const C** input,C** end,unsigned version){
    const C* p=*input;
    while(*p==' ' || (*p>=9 && *p<=13) || (*p>=128 && inquire(version,sizeof(C),*p,Space)))++p;
    const int sign=*p=='-'?Minus:0;
    if(sign || *p=='+')++p;
    int kind=sign|Decimal;
    if((*p|32)=='i' || (*p|32)=='n'){
        if(word(p,"inf")){
            p+=3;
            if(word(p,"inity"))p+=5;
            kind=sign|Infinity;
        }else if(word(p,"nan")){
            p+=3;
            kind=Nan;
            if(*p=='('){
                const C* q=p+1;
                while((*q>='0' && *q<='9') || ((*q|32)>='a' && (*q|32)<='z') || *q=='_' ||
                      (*q>=128 && inquire(version,sizeof(C),*q,Alnum)))++q;
                if(*q==')')p=q+1;
            }
        }else{p=*input;kind=Invalid;}
        if(end)*end=const_cast<C*>(p);
    }else if(p[0]=='0' && (p[1]|32)=='x'){
        const C* field=p+2;
        if(digit(field[*field=='.'])<16){p+=2;kind=sign|Hex;}
    }
    *input=p;
    return kind;
}

template<unsigned base,class C>
int digits(const C* original,const C* p,C** end,int* dst,int capacity,unsigned version){
    constexpr int group=base==10?9:7;
    constexpr bool sticky=base==10 && sizeof(C)==1;
    unsigned char kept[5*group+1]{};
    const int limit=(capacity<1?1:capacity>5?5:capacity)*group;
    int count=0;
    unsigned exponent=0;
    bool seen=false,nonzero_tail=false;
    dst[0]=dst[1]=0;
    for(int part=0;part<2;++part){
        const bool fraction=part!=0;
        if(fraction){
            if(!*p || *p=='e' || *p=='E' || *p=='p' || *p=='P')break;
            if(*p!=inquire(version,sizeof(C),*p,Radix))break;
            ++p;
        }
        for(unsigned d;(d=digit(*p))<base;++p){
            seen=true;
            if(count==0 && d==0){if(fraction)--exponent;continue;}
            if(count<limit+!sticky){
                kept[count++]=static_cast<unsigned char>(d);
                if(fraction)--exponent;
            }else{
                if(!fraction)++exponent;
                nonzero_tail|=d!=0;
            }
        }
    }
    if(sticky && nonzero_tail)++kept[limit-1];
    if(!sticky && count>limit){
        if(kept[limit]>=base/2)++kept[limit-1];
        count=limit;++exponent;
    }
    while(count && !kept[count-1]){--count;++exponent;}
    if(base==16)exponent*=4;
    if(seen && (*p|32)==(base==10?'e':'p')){
        const C* q=p+1;
        const bool neg=*q=='-';
        if(neg || *q=='+')++q;
        if(digit(*q)<10){
            unsigned e=0;
            do{if(e<100000000)e=e*10+digit(*q);++q;}while(digit(*q)<10);
            exponent+=neg?0U-e:e;p=q;
        }
    }
    dst[0]=static_cast<int>(exponent);
    if(end)*end=const_cast<C*>(seen?p:original);
    if(!count)return seen?1:0;
    int groups=(count+group-1)/group;
    for(int i=0,k=0;i<groups;++i){
        unsigned chunk=0;
        int n=i==0?count-(groups-1)*group:group;
        while(n--)chunk=base*chunk+kept[k++];
        dst[i+1]=static_cast<int>(chunk);
    }
    return groups;
}

template<class F> struct RawBits;
template<> struct RawBits<float>{using Type=unsigned;};
template<> struct RawBits<double>{using Type=unsigned long long;};
template<class F,class C> F convert(const C* input,C** end,int power,int* error,unsigned version){
    const C* p=input;
    const int kind=prefix(&p,end,version);
    if(error)*error=0;
    F value=0;
    switch(kind&~Minus){
    case Nan:return static_cast<F>(__builtin_nan(""));
    case Infinity:value=static_cast<F>(__builtin_inf());break;
    case Decimal:case Hex:{
        int words[4]{};
        const bool hex=(kind&~Minus)==Hex;
        constexpr int capacity=sizeof(F)==4?1:3;
        const int n=hex?digits<16>(input,p,end,words,capacity,version):digits<10>(input,p,end,words,capacity,version);
        if(n && words[1]){
            if(n==1 && !power && (hex || !words[0]) && static_cast<unsigned>(words[1])<=(1U<<24))
                value=static_cast<F>(words[1]);
            else{
                using Convert=F (__cdecl *)(const int*,int,int,int,int*);
                value=reinterpret_cast<Convert>(sto_field_services[sizeof(F)==4?1:2])(words,n,power,hex,error);
            }
            if(hex && words[0]){
                using Bits=typename RawBits<F>::Type;
                Bits bits=__builtin_bit_cast(Bits,value);
                FloatParts<Bits>{bits}.scale(&bits,words[0]);
                value=__builtin_bit_cast(F,bits);
            }
        }
        break;
    }}
    return (kind&Minus)?-value:value;
}
}
using NarrowSto=unsigned char;
using WideSto=unsigned short;
#define STO_FIELD(ver) \
EXPORT int prefix##ver(const NarrowSto** p,NarrowSto** end){return sto_field::prefix(p,end,ver);} \
EXPORT int decimal##ver(const NarrowSto* start,const NarrowSto* p,NarrowSto** end,int* words,int n){return sto_field::digits<10>(start,p,end,words,n,ver);} \
EXPORT int hexadecimal##ver(const NarrowSto* start,const NarrowSto* p,NarrowSto** end,int* words,int n){return sto_field::digits<16>(start,p,end,words,n,ver);}
STO_FIELD(80)
STO_FIELD(110)
STO_FIELD(120)
#undef STO_FIELD
#define STO_CONVERT(name,ver,F,C) \
EXPORT F name##ver(const C* p,C** end,int power){return sto_field::convert<F>(p,end,power,nullptr,ver);} \
EXPORT F name##_checked##ver(const C* p,C** end,int power,int* error){return sto_field::convert<F>(p,end,power,error,ver);}
STO_CONVERT(wide_float,140,float,WideSto)
STO_CONVERT(wide_double,140,double,WideSto)
#define STO_NARROW(ver) STO_CONVERT(narrow_float,ver,float,NarrowSto) STO_CONVERT(narrow_double,ver,double,NarrowSto)
STO_NARROW(80)
STO_NARROW(90)
STO_NARROW(100)
STO_NARROW(110)
STO_NARROW(120)
STO_NARROW(140)
#undef STO_NARROW
#undef STO_CONVERT

namespace sto_field {
#ifdef __i386__
// Win32 的 64 位除法沿用現有 ntdll 客體常式。
inline unsigned long long RtlExtendedLargeIntegerDivide(unsigned long long n,unsigned d,unsigned* remainder){
    using Divide=unsigned long long (__stdcall *)(unsigned long long,unsigned,unsigned*);
    return reinterpret_cast<Divide>(sto_field_services[3])(n,d,remainder);
}
#endif
#include "crt_text_integer.h"
struct IntegerInput {const NarrowSto* text;unsigned version;};
static unsigned integer_unit(void* data,__SIZE_TYPE__ offset){
    return static_cast<IntegerInput*>(data)->text[offset];
}
static int integer_space(void* data,unsigned c){
    return inquire(static_cast<IntegerInput*>(data)->version,1,c,Space)!=0;
}
template<class U,bool signed_value>
static __attribute__((noinline)) U integer(const NarrowSto* source,NarrowSto** end,int base,int* error,unsigned version){
    if(error)*error=0;
    const NarrowSto* p=source;
    bool negative=false;
    // 有號的 STL 入口先取自身符號，再用無號入口讀取量值。
    if(signed_value && p){
        while(*p==' ' || (*p>=9 && *p<=13) || (*p>=128 && inquire(version,1,*p,Space)))++p;
        negative=*p=='-';
        if(negative || *p=='+')++p;
    }
    CrtIntegerResult parsed{};
    if(p && (base==0 || (base>=2 && base<=36))){
        IntegerInput input{p,version};
        constexpr unsigned flags=CrtIntUnsigned|(sizeof(U)==8?CrtInt64:0);
        parsed=crt_scan_integer(&input,integer_unit,integer_space,flags,static_cast<unsigned>(base));
    }
    if(end)*end=const_cast<NarrowSto*>(parsed.consumed?p+parsed.consumed:source);
    const auto converted=x64arm::msvcp_detail::convert_integer(parsed.value,negative,parsed.range_error!=0,sizeof(U)*8,signed_value);
    if(converted.failed){
        if(error)*error=1;
        reinterpret_cast<int (__cdecl *)(int)>(sto_field_services[4])(34);
    }
    return static_cast<U>(converted.bits);
}
}
#define INT_ENTRY(name,ver,U,sign) \
EXPORT U integer_##name##ver(const NarrowSto* p,NarrowSto** end,int base){return sto_field::integer<U,sign>(p,end,base,nullptr,ver);} \
EXPORT U integer_##name##x##ver(const NarrowSto* p,NarrowSto** end,int base,int* err){return sto_field::integer<U,sign>(p,end,base,err,ver);}
#define INT_LONG(ver) \
EXPORT unsigned integer_lx##ver(const NarrowSto* p,NarrowSto** end,int base,int* err){return sto_field::integer<unsigned,true>(p,end,base,err,ver);} \
INT_ENTRY(ul,ver,unsigned,false)
#define INT_ALL(ver) INT_LONG(ver) INT_ENTRY(ll,ver,unsigned long long,true) INT_ENTRY(ull,ver,unsigned long long,false)
INT_LONG(80)
INT_ALL(90)
INT_ALL(100)
INT_ALL(110)
INT_ALL(120)
INT_ALL(140)
#undef INT_ALL
#undef INT_LONG
#undef INT_ENTRY
