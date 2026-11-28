#include "crt_wide_transform.h"
// VC6～VC7.1 的 mbstate_t 是四位元組。未明示狀態時，各 DLL 的可續行讀取入口各自保有前綴。
extern "C" { __declspec(dllexport) unsigned legacy_mbstate[3][3]{}; }
CELL legacy_mb_services[3]{};
struct LegacyConversion {
    unsigned vector[2];
    LegacyConversion(){
        using Snapshot=unsigned long long (__cdecl *)();
        const auto packed=reinterpret_cast<Snapshot>(legacy_mb_services[0])();
        vector[0]=static_cast<unsigned>(packed);
        vector[1]=static_cast<unsigned>(packed>>32);
    }
    int decode(Wide* out,const char* text,Word count,unsigned* state) const {
        return decode_char<0>(out,reinterpret_cast<const unsigned char*>(text),count,state,vector);
    }
    int encode(char* out,Wide c) const {return encode_char<0>(out,c,nullptr,vector);}
};

EXPORT Wide legacy_btowc(int c){
    if(static_cast<unsigned>(c)>255)return 0xffff;
    const char byte=static_cast<char>(c);
    Wide result=0;
    unsigned state=0;
    return LegacyConversion{}.decode(&result,&byte,1,&state)<0?0xffff:result;
}
EXPORT int legacy_wctob(Wide c){
    if(c==0xffff)return -1;
    char bytes[8];
    return LegacyConversion{}.encode(bytes,c)==1?static_cast<unsigned char>(bytes[0]):-1;
}
EXPORT Word legacy_wcrtomb(char* out,Wide c,unsigned* state){
    if(!out){if(state)*state=0;return 1;}
    return static_cast<Word>(LegacyConversion{}.encode(out,c));
}
static Word legacy_decode_one(Wide* out,const char* text,Word count,unsigned* state){
    if(!text){*state=0;return 0;}
    if(!count)return 0;
    return static_cast<Word>(LegacyConversion{}.decode(out,text,count,state));
}
static Word legacy_decode_string(Wide* out,const char** input,Word limit,unsigned* state){
    if(out && !limit)return 0;
    const char* cursor=*input;
    unsigned local=*state;
    const LegacyConversion cvt;
    Word written=0;
    while(!out || written<limit){
        const char* start=cursor;
        Wide c=0;
        // 逐位元組續行，即使前綴來自上一次呼叫，來源也只前進本次消耗的位元組。
        int result;
        do {result=cvt.decode(&c,cursor++,1,&local);} while(result==-2);
        if(result<0){
            if(out){*input=start;*state=local;}
            return static_cast<Word>(-1);
        }
        if(out)out[written]=c;
        if(!c){cursor=nullptr;break;}
        ++written;
    }
    if(out){*input=cursor;*state=local;}
    return written;
}
#define LEGACY_RESTART(version,row) \
    EXPORT Word legacy_mbrlen##version(const char* s,Word n,unsigned* state){return legacy_decode_one(nullptr,s,n,state?state:&legacy_mbstate[row][0]);} \
    EXPORT Word legacy_mbrtowc##version(Wide* out,const char* s,Word n,unsigned* state){return legacy_decode_one(out,s,n,state?state:&legacy_mbstate[row][1]);} \
    EXPORT Word legacy_mbsrtowcs##version(Wide* out,const char** src,Word n,unsigned* state){return legacy_decode_string(out,src,n,state?state:&legacy_mbstate[row][2]);}
LEGACY_RESTART(60,0)
#ifdef __i386__
LEGACY_RESTART(70,1)
LEGACY_RESTART(71,2)
#endif
#undef LEGACY_RESTART
EXPORT Word legacy_wcsrtombs(char* out,const Wide** input,Word limit,unsigned* state){
    if(state)*state=0;
    if(out && !limit)return 0;
    const LegacyConversion cvt;
    const Wide* cursor=*input;
    Word written=0;
    while(!out || written<limit){
        char bytes[8];
        const Wide c=*cursor;
        const int n=cvt.encode(bytes,c);
        if(n<0){if(out)*input=cursor;return static_cast<Word>(-1);}
        if(out){
            if(static_cast<Word>(n)>limit-written)break;
            for(int i=0;i<n;++i)out[written+i]=bytes[i];
        }
        if(!c){cursor=nullptr;break;}
        written+=static_cast<Word>(n);
        ++cursor;
    }
    if(out)*input=cursor;
    return written;
}
EXPORT Wide legacy_wctrans(const char* property){
    return property?crt_wide_transform::property([&](unsigned i){return property[i];}):0;
}
EXPORT Wide legacy_towctrans(Wide c,Wide descriptor){
    using Map=Wide (__cdecl *)(Wide);
    return reinterpret_cast<Map>(legacy_mb_services[descriptor==crt_wide_transform::upper?1:2])(c);
}
