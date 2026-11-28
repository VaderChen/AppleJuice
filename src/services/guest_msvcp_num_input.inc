#include "msvcp_integer_conversion.hpp"

// Win64 的按值迭代器以指標傳遞；VC8 的第一個字組保留容器身分。
EXPORT __attribute__((section(".rdata"))) const volatile Address num_input_field{},num_input_real{};
namespace {
using InputField=int (__cdecl *)(unsigned,unsigned,const void*,char*,void*,void*,unsigned,void*);
template<unsigned Words> struct InputIterator {Address word[Words];};
#ifdef __i386__
template<class Iter> using InputArg=Iter;
template<class Iter> static Iter input_copy(Iter it){return it;}
#else
template<class Iter> using InputArg=const Iter*;
template<class Iter> static Iter input_copy(const Iter* it){return *it;}
#endif

// _Getifld 已完成 locale 與基數判斷，去除前綴及前導零。只須處理規範化的十六進位以下數字。
static msvcp_detail::IntegerConversion input_integer_value(const char* text,unsigned radix,unsigned slot,unsigned width){
    const bool negative=*text=='-';
    if(negative || *text=='+')++text;
    if(!*text)return {0,true};
    unsigned long long value=0;
    bool overflow=false;
    const auto threshold=radix==16?~0ULL/16:radix==8?~0ULL/8:~0ULL/10;
    const unsigned remainder=radix==16?15:radix==8?7:5;
    while(*text){
        const unsigned c=static_cast<unsigned char>(*text++);
        const unsigned digit=c<='9'?c-'0':(c|32U)-'a'+10;
        if(value>threshold || (value==threshold && digit>remainder))overflow=true;
        else value=value*radix+digit;
    }
    return msvcp_detail::convert_integer(value,negative,overflow,width,slot==6 || slot==8 || slot==11,slot==11);
}
static __attribute__((noinline)) void get_integer(unsigned version,unsigned kind,unsigned slot,const void* facet,
        void* first,void* last,unsigned char* ios,int* state,void* output){
    const msvcp_ios::Layout layout{sizeof(void*),version};
    auto* location=ios+layout.locale();
    void* locale=version==60?static_cast<void*>(location):*reinterpret_cast<void**>(location);
    const unsigned flags=slot==1?0x800U:*reinterpret_cast<unsigned*>(ios+layout.flags());
    char text[32];
    const unsigned parsed=reinterpret_cast<InputField>(num_input_field)(version,kind,facet,text,first,last,flags,locale);
    const unsigned base=parsed&255U;
    const unsigned width=slot==1?sizeof(void*)*8:slot==10?16:slot==5 || slot==6?64:32;
    const auto result=input_integer_value(text,base?base:10,slot,width);
    const bool failed=result.failed || (parsed&0x100);
    if(!failed || version>=100){
        if(slot==11)*static_cast<unsigned char*>(output)=static_cast<unsigned char>(result.bits);
        else if(width==16)*static_cast<unsigned short*>(output)=static_cast<unsigned short>(result.bits);
        else if(width==32)*static_cast<unsigned*>(output)=static_cast<unsigned>(result.bits);
        else *static_cast<unsigned long long*>(output)=result.bits;
    }
    if(failed)*state=version>=100?2:(*state|2);
    const auto index=unsigned(version==80);
    const auto head=static_cast<Address*>(first)[index],tail=static_cast<Address*>(last)[index];
    if(version>=100?bool(head)==bool(tail):!head)*state|=1;
}
template<unsigned Version,unsigned Kind,unsigned Slot,class Iter>
static Iter* get_numeric_member(const void* self,Iter* result,InputArg<Iter> first,InputArg<Iter> last,
                                unsigned char* ios,int* state,void* value){
    alignas(16) Iter begin=input_copy(first),end=input_copy(last);
    constexpr msvcp_ios::Layout layout{sizeof(void*),Version};
    if((Slot>=2 && Slot<=4) || (Slot==11 && (*reinterpret_cast<unsigned*>(ios+layout.flags())&0x4000U))){
        using Read=void (__cdecl *)(unsigned,unsigned,unsigned,Address*,Address*,void*,int*,void*);
        const auto read=reinterpret_cast<Read>(num_input_real);
        read(Version,Kind,Slot,begin.word+(Version==80),end.word+(Version==80),ios,state,value);
    }else get_integer(Version,Kind,Slot,self,&begin,&end,ios,state,value);
    *result=begin;
    return result;
}
}
#define NG_ENTRY(V,K,S,W) \
    EXPORT InputIterator<W>* MEMBER ngbase##V##_##K##_##S(const void* self,InputIterator<W>* out,InputArg<InputIterator<W>> first, \
            InputArg<InputIterator<W>> last,unsigned char* ios,int* state,void* value){ \
        return get_numeric_member<V,K,S,InputIterator<W>>(self,out,first,last,ios,state,value); \
    }
#define NG_WORDS(V,K,W) NG_ENTRY(V,K,1,W) NG_ENTRY(V,K,7,W) NG_ENTRY(V,K,8,W) NG_ENTRY(V,K,10,W)
#define NG_KIND(V,K,W) NG_WORDS(V,K,W) NG_ENTRY(V,K,5,W) NG_ENTRY(V,K,6,W) NG_ENTRY(V,K,11,W) NG_ENTRY(V,K,2,W) NG_ENTRY(V,K,3,W) NG_ENTRY(V,K,4,W)
#define NG_VERSION(V,W) NG_KIND(V,0,W) NG_KIND(V,1,W) NG_KIND(V,2,W)
// VC6 x86 的 64 位元多載與數字 bool 路徑也供串流內部使用。
NG_KIND(60,0,2) NG_KIND(60,1,2)
#ifdef __i386__
NG_VERSION(70,2) NG_VERSION(71,2)
#endif
NG_VERSION(80,3) NG_VERSION(90,2) NG_VERSION(100,2) NG_VERSION(110,2) NG_VERSION(120,2) NG_VERSION(140,2)
#undef NG_VERSION
#undef NG_KIND
#undef NG_WORDS
#undef NG_ENTRY
