#include "guest_msvcp_output_iterator.hpp"
namespace {
struct NumOutputFacet {void* vptr; Count references; OldConversion conversion;};
static_assert(__builtin_offsetof(NumOutputFacet,conversion)==2*sizeof(void*));

Wide numeric_widen(const NumOutputFacet* facet,char c) {
    // 靜態 _Putc 使用目前 CRT locale 的 btowc；提升後的 EOF 仍回傳 WEOF。
    if(!facet && c==-1)return 0xffff;
    const auto byte=static_cast<unsigned char>(c);
    if(facet && direct(byte,page(facet->conversion)))return static_cast<Wide>(byte);
    Wide value{};
    ConversionState state{};
    const auto count=guest_old_Mbrtowc(&value,&c,1,&state,facet?&facet->conversion:nullptr);
    return !facet && count<0?static_cast<Wide>(0xffff):value;
}

template<class It,class Unit,class Write>
It* output_span(It* result,It iter,const Unit* text,Count count,Write write) {
    for(Count i=0;i<count;++i)emit_numeric_unit(iter,text[i],write);
    *result=iter;return result;
}
template<class It,class Unit,class Write>
It* output_repeat(It* result,It iter,Unit c,Count count,Write write) {
    for(Count i=0;i<count;++i)emit_numeric_unit(iter,c,write);
    *result=iter;return result;
}
template<class Unit> Unit output_byte(const NumOutputFacet* facet,char c) {
    if constexpr(sizeof(Unit)==1)return static_cast<unsigned char>(c);
    else return numeric_widen(facet,c);
}
template<class It,class Write>
It* output_widen(const NumOutputFacet* facet,It* result,It iter,const char* text,Count count,Write write) {
    for(Count i=0;i<count;++i)emit_numeric_unit(iter,numeric_widen(facet,text[i]),write);
    *result=iter;return result;
}
template<char Marker,class It,class Unit,class Write>
It* output_groups(const NumOutputFacet* facet,It* result,It iter,const char* text,Count count,Unit separator,Write write) {
    // 先找出目前這一組的邊界，再寫入。overflow 覆寫可在回呼中改動尚未輸出的資料。
    while(count){
        Count span=0;
        while(span<count && text[span]!=Marker)++span;
        for(Count i=0;i<span;++i)emit_numeric_unit(iter,output_byte<Unit>(facet,text[i]),write);
        if(span==count)break;
        if(separator)emit_numeric_unit(iter,separator,write);
        text+=span+1;count-=span+1;
    }
    *result=iter;return result;
}
}

// VC6／VC7 的輔助成員為 static；VC7.1 起是 cdecl 成員，x86 的 this 也在堆疊上。
#define NUM_STATIC(prefix,It,U,write) \
    EXPORT It* __cdecl prefix##span(It* r,It d,const U* s,Count n){return output_span(r,d,s,n,write);} \
    EXPORT It* __cdecl prefix##repeat(It* r,It d,U c,Count n){return output_repeat(r,d,c,n,write);}
#define NUM_MEMBER(prefix,It,U,write) \
    EXPORT It* __cdecl prefix##span(const void*,It* r,It d,const U* s,Count n){return output_span(r,d,s,n,write);} \
    EXPORT It* __cdecl prefix##repeat(const void*,It* r,It d,U c,Count n){return output_repeat(r,d,c,n,write);}
#define NUM_STATIC_SET(ver,buf) \
    NUM_STATIC(npout##ver##d_,NumDest,unsigned char,npstream##buf##d) \
    NUM_STATIC(npout##ver##w_,NumDest,Wide,npstream##buf##w) \
    EXPORT NumDest* __cdecl npout##ver##w_bytes(NumDest* r,NumDest d,const char* s,Count n){ \
        return output_widen(nullptr,r,d,s,n,npstream##buf##w);}
#define NUM_MEMBER_SET(ver,It,buf) \
    NUM_MEMBER(npout##ver##d_,It,unsigned char,npstream##buf##d) \
    NUM_MEMBER(npout##ver##w_,It,Wide,npstream##buf##w)
#define NUM_GROUPS(ver,It,buf,marker) \
    NUM_MEMBER_SET(ver,It,buf) \
    EXPORT It* __cdecl npout##ver##w_bytes(const NumOutputFacet* f,It* r,It d,const char* s,Count n){ \
        return output_widen(f,r,d,s,n,npstream##buf##w);} \
    EXPORT It* __cdecl npout##ver##d_group(const NumOutputFacet* f,It* r,It d,const char* s,Count n,unsigned char sep){ \
        return output_groups<marker>(f,r,d,s,n,sep,npstream##buf##d);} \
    EXPORT It* __cdecl npout##ver##w_group(const NumOutputFacet* f,It* r,It d,const char* s,Count n,Wide sep){ \
        return output_groups<marker>(f,r,d,s,n,sep,npstream##buf##w);}
NUM_STATIC_SET(60,60)
#ifdef __i386__
NUM_STATIC_SET(70,90)
NUM_GROUPS(71,NumDest,90,',')
#endif
NUM_GROUPS(80,NumDest80,90,'\0')
NUM_GROUPS(90,NumDest,90,'\0')
NUM_GROUPS(100,NumDest,100,'\0')
NUM_MEMBER_SET(110,NumDest,140)
#undef NUM_GROUPS
#undef NUM_MEMBER_SET
#undef NUM_STATIC_SET
#undef NUM_MEMBER
#undef NUM_STATIC
