#define EXPORT extern "C" __declspec(dllexport)
#ifdef __i386__
#define MEMBER __attribute__((thiscall))
#else
#define MEMBER
#endif
#include "guest_msvcp_mp_integer.inc"
#include "guest_msvcp_launch.inc"
#include "msvcp_future_message.hpp"
EXPORT const char* future_error_message(int code){return x64arm::msvcp_future::message(static_cast<unsigned>(code));}
EXPORT const char* future_error_message11(unsigned code){return x64arm::msvcp_future::message(code,0);}
using Word=__UINTPTR_TYPE__;
struct FutureException {Word base[3];int code;};
EXPORT const char* MEMBER future_what(const FutureException* error){return future_error_message(error->code);}
EXPORT const char* MEMBER future_what11(const FutureException* error){return future_error_message11(static_cast<unsigned>(error->code));}
using Wide=unsigned short;
#include "msvcp_money_field.hpp"
#include "msvcp_ios_access.hpp"
#include "guest_msvcp_output_iterator.hpp"
#include "crt_output_format.h"
#define CELL EXPORT __attribute__((section(".rdata"))) const volatile Word
CELL money_scope{},money_write[3][2]{},money_printf{},money_length_error{},money_tables[5][3][4]{};
#include "guest_msvcp_random_math.inc"
// MSVC 的 long double 採 binary64，兩個入口均由最高次項起算。
EXPORT double stl_polynomial(double x,const double* coefficients,int degree){
#pragma clang fp contract(off)
    double result=*coefficients;
    while(degree>0){
        result=result*x+*++coefficients;
        --degree;
    }
    return result;
}

CELL money_input_tables[5][3][4]{};
CELL money_cvt[5]{},money_create{};
using Field=x64arm::msvcp_money::Field<Word>;
using Scope=void (__cdecl *)(unsigned,unsigned,Field*,void*,bool,void*);
struct CowString {Word allocator,data,size,capacity;};
struct SmallString {Word allocator;alignas(Word) unsigned char storage[16];Word size,capacity;};
struct ModernMoneyString {alignas(Word) unsigned char storage[16];Word size,capacity;};
constexpr unsigned money_row(unsigned version){return version>=120?2:version!=60;}
constexpr unsigned money_method(unsigned version,unsigned slot){return slot+(version>=120?2:0);}
template<class Unit> struct View {
    const Unit* data;Word size;
};
template<class Unit> static View<Unit> string_view(const void* object,unsigned ver){
    if(ver==60){const auto& s=*static_cast<const CowString*>(object);return {reinterpret_cast<const Unit*>(s.data),s.size};}
    if(ver>=120){
        const auto& s=*static_cast<const ModernMoneyString*>(object);
        return {s.capacity<16/sizeof(Unit)?reinterpret_cast<const Unit*>(s.storage):*reinterpret_cast<const Unit*const*>(s.storage),s.size};
    }
    const auto& s=*static_cast<const SmallString*>(object);
    return {s.capacity<16/sizeof(Unit)?reinterpret_cast<const Unit*>(s.storage):*reinterpret_cast<const Unit*const*>(s.storage),s.size};
}
EXPORT const char* MEMBER legacy_string_what(const Word* error){
    return string_view<char>(error+3,90).data;
}
struct Punct {void** table;};
template<class Unit> static View<Unit> text(Field& f,Punct* facet,unsigned index,unsigned slot){
    using Getter=void* (MEMBER *)(Punct*,void*);
    reinterpret_cast<Getter>(facet->table[money_method(f.version,slot)])(facet,f.strings[index]);
    f.built|=1U<<index;
    return string_view<Unit>(f.strings[index],static_cast<unsigned>(f.version));
}
template<class R> static R scalar(Punct* facet,unsigned version,unsigned slot){
    return reinterpret_cast<R (MEMBER *)(Punct*)>(facet->table[money_method(version,slot)])(facet);
}
struct Pattern {char items[4];};
struct Groups {
    Word left,count,last;
};
// 由右向左決定分組，輸出時反向走訪同一套間距，避免複製或反覆插入金額字串。
static Groups groups(Word integer,View<signed char> rules){
    Groups g{integer,0,0};
    while(g.last<rules.size && rules.data[g.last]>0 && rules.data[g.last]!=127){
        const auto step=static_cast<Word>(rules.data[g.last]);
        if(g.left<=step)break;
        if(g.last+1==rules.size || rules.data[g.last+1]<=0){
            const auto repeats=(g.left-1)/step;g.left-=repeats*step;g.count+=repeats;break;
        }
        g.left-=step;++g.count;++g.last;
    }
    return g;
}
template<class Unit> struct WriteResult {using Type=Wide;};
template<> struct WriteResult<unsigned char> {using Type=int;};
template<class Unit> static void format_money(Field& f,Punct* facet){
    const unsigned ver=static_cast<unsigned>(f.version);
    const bool modern=ver>=80;
    const x64arm::msvcp_ios::Layout layout{sizeof(Word),ver};
    auto ios=reinterpret_cast<unsigned char*>(f.ios);
    const auto& flags=*reinterpret_cast<volatile unsigned*>(ios+layout.flags());
    auto* width=ios+layout.width();
    int fractional=0;
    if(!modern)fractional=scalar<int>(facet,ver,7);
    const auto grouping=text<signed char>(f,facet,0,3);
    if(modern)fractional=scalar<int>(facet,ver,7);
    const Word fraction=modern && fractional<0?0U-static_cast<unsigned>(fractional):static_cast<Word>(fractional);
    const Word n=f.size+f.trailing,integer=n>fraction?n-fraction:0;
    if(ver>=71 && !integer && fraction>=~Word(0)/sizeof(Unit)-1)
        reinterpret_cast<void (__cdecl *)()>(money_length_error)();
    const bool use_separator=integer && grouping.size && grouping.data[0]>0 && (ver<71 || grouping.data[0]!=127);
    const Unit separator=use_separator?scalar<Unit>(facet,ver,2):0;
    const Groups g=groups(integer,grouping);
    const Word zeroes=integer?0:fraction-n+1;
    Pattern pattern{};
    using GetPattern=Pattern* (MEMBER *)(Punct*,Pattern*);
    reinterpret_cast<GetPattern>(facet->table[money_method(ver,f.negative?9:8)])(facet,&pattern);
    auto sign=text<Unit>(f,facet,1,f.negative?6:5);
    View<Unit> symbol{};
    if(flags&8U)symbol=text<Unit>(f,facet,2,4);
    Word length=0;
    bool internal=false;
    for(unsigned i=0;i<4;++i)switch(pattern.items[i]){
        case '$':length+=symbol.size;break;
        case '+':length+=sign.size;break;
        case 'v':length+=n+g.count+zeroes+(fraction!=0);break;
        case ' ':length+=modern;internal|=!modern || i!=3;break;
        case 'x':internal|=modern && i!=3;break;
    }
    const auto align=flags&0x1c0U;
    const long long w=layout.count_bytes()==8?*reinterpret_cast<const long long*>(width):
        *reinterpret_cast<const int*>(width);
    Word pad=w>0 && static_cast<Word>(w)>length?static_cast<Word>(w)-length:0;
    NumDest it{static_cast<unsigned char>(f.failed),reinterpret_cast<void*>(f.stream)};
    using Ret=typename WriteResult<Unit>::Type;
    using Write=Ret (MEMBER *)(void*,Unit);
    const auto write=reinterpret_cast<Write>(money_write[money_row(ver)][sizeof(Unit)!=1]);
    const auto put=[&](Unit c){emit_numeric_unit(it,c,write);};
    const auto repeat=[&](Unit c,Word count){while(count--)put(c);};
    const auto emit=[&](View<Unit> s){for(Word i=0;i<s.size;++i)put(s.data[i]);};
    const Unit fill=static_cast<Unit>(f.fill);
    const Unit zero=static_cast<Unit>(f.zero);
    if(align!=0x40 && (align!=0x100 || !internal)){repeat(fill,pad);pad=0;}
    const auto digits=reinterpret_cast<const Unit*>(f.digits);
    const auto digit=[&](Word i){return i<f.size?digits[i]:zero;};
    for(char part:pattern.items)switch(part){
        case '$':emit(symbol);break;
        case '+':if(sign.size)put(sign.data[0]);break;
        case 'v':{
            Word index=0;
            for(;index<g.left;++index)put(digit(index));
            for(Word j=g.count;j;--j){
                put(separator);
                const auto rule=j-1<g.last?j-1:g.last;
                const Word end=index+static_cast<unsigned>(grouping.data[rule]);
                for(;index<end;++index)put(digit(index));
            }
            if(zeroes && (fraction || ver>=71))put(zero);
            if(fraction){
                put(scalar<Unit>(facet,ver,1));
                if(zeroes)repeat(zero,zeroes-1);
                for(;index<n;++index)put(digit(index));
            }
            break;
        }
        case ' ':if(modern)put(fill);[[fallthrough]];
        case 'x':if(align==0x100 && (modern || part==' ')){repeat(fill,pad);pad=0;}break;
    }
    for(Word i=1;i<sign.size;++i)put(sign.data[i]);
    if(layout.count_bytes()==8)*reinterpret_cast<long long*>(width)=0;
    else *reinterpret_cast<int*>(width)=0;
    repeat(fill,pad);f.failed=it.failed;
}
EXPORT void __cdecl format_money8(Field* f,Punct* facet){format_money<unsigned char>(*f,facet);}
EXPORT void __cdecl format_money16(Field* f,Punct* facet){format_money<Wide>(*f,facet);}

CELL money_locale_lock[2]{},money_ctype{},money_modern_ctype{},money_ctype_error{},money_byte_is{},money_default_wide_is{},money_bad_cast{};
template<class It,class Unit> static It* run(unsigned ver,unsigned kind,Field& f,It* result,It dest,void* ios,Unit fill,bool intl,void* owned){
    f.version=ver;f.kind=kind;f.ios=reinterpret_cast<Word>(ios);f.fill=fill;
    f.stream=reinterpret_cast<Word>(dest.stream);f.failed=dest.failed;f.built=0;
    reinterpret_cast<Scope>(money_scope)(ver,kind,&f,ios,intl,owned);
    dest.failed=static_cast<unsigned char>(f.failed);*result=dest;return result;
}
template<unsigned V,unsigned K,class It,class Unit,class String>
static It* put_field(It* result,It dest,void* ios,Unit fill,bool intl,bool neg,String* value){
    const auto digits=string_view<Unit>(value,V);
    Field f;f.source=reinterpret_cast<Word>(digits.data);f.size=digits.size;f.trailing=0;f.negative=neg;f.zero='0';
    return run(V,K,f,result,dest,ios,fill,intl,value);
}
template<class Unit> static bool old_digit(Punct* type,Unit c){
    if constexpr(sizeof(Unit)==1){
        if(!type)return c>='0' && c<='9';
        return reinterpret_cast<bool (MEMBER *)(Punct*,short,char)>(money_byte_is)(type,4,static_cast<char>(c));
    }else{
        using Is=bool (MEMBER *)(Punct*,short,Wide);
        const auto method=type?reinterpret_cast<Is>(type->table[2]):reinterpret_cast<Is>(money_default_wide_is);
        return method(type,4,c);
    }
}
static Punct* money_character_type(unsigned ver,unsigned kind,void* ios){
    const auto layout=x64arm::msvcp_ios::Layout{sizeof(Word),ver};
    auto loc=reinterpret_cast<void***>(static_cast<unsigned char*>(ios)+layout.locale());
    void* imp=ver==60?static_cast<void*>(*loc):(*loc)[ver>=140];
    using Lock=void (__cdecl *)();
    reinterpret_cast<Lock>(money_locale_lock[0])();
    const auto lookup=ver>=120?money_modern_ctype:money_ctype;
    const auto found=reinterpret_cast<Word (__cdecl *)(unsigned,unsigned,void*)>(lookup)(ver,kind,imp);
    reinterpret_cast<Lock>(money_locale_lock[1])();
    if(ver>=120 && found<=1)reinterpret_cast<void (__cdecl *)(unsigned)>(money_ctype_error)(static_cast<unsigned>(found));
    if(found==1)reinterpret_cast<void (__cdecl *)()>(money_bad_cast)();
    return reinterpret_cast<Punct*>(found);
}
template<class Unit> static void money_widen(Punct* type,const char* first,const char* last,Unit* out){
    using Widen=const char* (MEMBER *)(Punct*,const char*,const char*,Unit*);
    reinterpret_cast<Widen>(type->table[sizeof(Unit)==1?7:11])(type,first,last,out);
}
template<class Unit> static unsigned digit_index(const Unit* atoms,Unit ch){
    unsigned index=0;
    while(index<10 && atoms[index]!=ch)++index;
    return index;
}
static constexpr char money_atoms[]="0123456789-";
template<class It,class Unit>
static __attribute__((noinline)) It* put_string(unsigned version,unsigned kind,It* result,It dest,void* ios,Unit fill,bool intl,const void* source){
    auto ctype=version<=70?money_character_type(version,kind,ios):nullptr;
    auto digits=string_view<Unit>(source,version);
    Unit atoms[sizeof(money_atoms)];
    if(version>=120)money_widen(money_character_type(version,kind,ios),money_atoms,money_atoms+sizeof(money_atoms),atoms);
    const Unit zero=version>=120?atoms[0]:'0';
    const Unit minus=version>=120?atoms[10]:'-';
    Field f;f.negative=digits.size && *digits.data==minus;f.zero=zero;
    if(f.negative){++digits.data;--digits.size;}
    Word n=0;
    while(n<digits.size){
        const auto ch=digits.data[n];
        if(!(version>=120?digit_index(atoms,ch)<10:version<=70?old_digit(ctype,ch):ch>='0' && ch<='9'))break;
        ++n;
    }
    if(version<=70){if(n==digits.size)(void)old_digit(ctype,static_cast<Unit>(0));}
    f.source=reinterpret_cast<Word>(n?digits.data:&zero);f.size=n?n:1;f.trailing=0;
    return run(version,kind,f,result,dest,ios,fill,intl,nullptr);
}
static int print_amount(char* out,const char* format,...){
    using Print=int (__cdecl *)(unsigned long long,char*,Word,const char*,void*,__builtin_va_list);
    __builtin_va_list args;
    __builtin_va_start(args,format);
    const int n=reinterpret_cast<Print>(money_printf)(x64arm_crt_output_options(0),out,40,format,nullptr,args);
    __builtin_va_end(args);return n;
}
template<class It,class Unit>
static __attribute__((noinline)) It* put_amount(unsigned version,unsigned kind,It* result,It dest,void* ios,Unit fill,bool intl,double amount){
    Field f;f.negative=amount<0;f.zero='0';
    if(f.negative)amount=-amount;
    f.trailing=0;
    while(amount>=1e35 && f.trailing<5000){amount/=1e10;f.trailing+=10;}
    char buf[40];const int n=print_amount(buf,"%.0Lf",amount);
    Unit digits[40];
    if(version>=120){
        if(n<0){*result=dest;return result;}
        auto* type=money_character_type(version,kind,ios);
        const char zero='0';Unit unit;
        money_widen(type,&zero,&zero+1,&unit);
        f.zero=unit;
        money_widen(type,buf,buf+n,digits);
    }else for(int i=0;i<n;++i)digits[i]=static_cast<unsigned char>(buf[i]);
    f.source=reinterpret_cast<Word>(digits);f.size=n>0?static_cast<unsigned>(n):0;
    return run(version,kind,f,result,dest,ios,fill,intl,nullptr);
}
#ifdef __i386__
#define OWNED(T) T value
#define OBJECT (&value)
#else
#define OWNED(T) T* value
#define OBJECT value
#endif
#define MONEY_OUTPUT(V,K,It,U) \
    EXPORT It* MEMBER mstring##V##_##K(const void*,It* out,It dest,bool intl,void* ios,U fill,const void* value){ \
        return put_string(V,K,out,dest,ios,fill,intl,value);} \
    EXPORT It* MEMBER mamount##V##_##K(const void*,It* out,It dest,bool intl,void* ios,U fill,double value){ \
        return put_amount(V,K,out,dest,ios,fill,intl,value);}
#define METHODS(V,K,It,U,S) \
    EXPORT It* MEMBER mfield##V##_##K(const void*,It* out,It dest,bool intl,void* ios,U fill,bool neg,OWNED(S)){ \
        return put_field<V,K>(out,dest,ios,fill,intl,neg,OBJECT);} \
    MONEY_OUTPUT(V,K,It,U)
#define THREE(V,I) METHODS(V,0,I,unsigned char,SmallString) METHODS(V,1,I,Wide,SmallString) METHODS(V,2,I,Wide,SmallString)
METHODS(60,0,NumDest,unsigned char,CowString) METHODS(60,1,NumDest,Wide,CowString)
#ifdef __i386__
THREE(70,NumDest) THREE(71,NumDest)
#endif
THREE(80,NumDest80) THREE(90,NumDest)
#define MODERN_MONEY_OUTPUT(V) MONEY_OUTPUT(V,0,NumDest,unsigned char) MONEY_OUTPUT(V,1,NumDest,Wide) MONEY_OUTPUT(V,2,NumDest,Wide)
MODERN_MONEY_OUTPUT(120) MODERN_MONEY_OUTPUT(140)
#undef MODERN_MONEY_OUTPUT
#undef MONEY_OUTPUT
struct Facet {Word table,refs;};
template<unsigned V,unsigned K,bool Input=false> static Facet* build(Facet* self,Word refs,bool supplied){
    constexpr unsigned row=V==60?0:V==70?1:V==71?2:V==80?3:4;
    self->table=reinterpret_cast<Word>(Input?&money_input_tables[row][K][1]:&money_tables[row][K][1]);self->refs=refs;
    if constexpr(V>=71){
        const auto cvt=supplied?reinterpret_cast<unsigned long long (__cdecl *)()>(money_cvt[row])():0;
        auto fields=reinterpret_cast<unsigned*>(self+1);fields[0]=static_cast<unsigned>(cvt);fields[1]=static_cast<unsigned>(cvt>>32);
    }
    return self;
}
#define FACET_LIFE(P,V,K,Input) \
    EXPORT Facet* MEMBER P##refs##V##_##K(Facet* self,Word refs){return build<V,K,Input>(self,refs,false);} \
    EXPORT Facet* MEMBER P##info##V##_##K(Facet* self,const void*,Word refs){return build<V,K,Input>(self,refs,true);} \
    EXPORT void MEMBER P##closure##V##_##K(Facet* self){build<V,K,Input>(self,0,false);}
using Create=Word (__cdecl *)(unsigned,unsigned,void**,const void*);
#define LIFE(V,K) FACET_LIFE(m,V,K,false) FACET_LIFE(g,V,K,true)
#define CATEGORY1(P,V,K,Base) EXPORT Word __cdecl P##cat##V##_##K(void** slot){ \
    return slot && !*slot?reinterpret_cast<Create>(money_create)(V,Base+K,slot,nullptr):3;}
#define CATEGORY2(P,V,K,Base) EXPORT Word __cdecl P##cat##V##_##K(void** slot,const void* locale){ \
    return slot && !*slot?reinterpret_cast<Create>(money_create)(V,Base+K,slot,locale):3;}
#define CAT1(V,K) LIFE(V,K) CATEGORY1(m,V,K,6) CATEGORY1(g,V,K,9)
#define CAT2(V,K) LIFE(V,K) CATEGORY2(m,V,K,6) CATEGORY2(g,V,K,9)
#define THREE_LIFE(M,V) M(V,0) M(V,1) M(V,2)
LIFE(60,0) LIFE(60,1)
EXPORT Word __cdecl mcat60(){return 3;}
#ifdef __i386__
THREE_LIFE(CAT1,70) THREE_LIFE(CAT1,71)
#endif
THREE_LIFE(CAT1,80) THREE_LIFE(CAT2,90)

#include "guest_msvcp_money_input.inc"
