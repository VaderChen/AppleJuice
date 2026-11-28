#include "msvcp_ios_access.hpp"

using x64arm::msvcp_ios::Accessor;
template<unsigned version,Accessor op,unsigned width=1>
static Size ios_access(Size self,Size value=0){
    return x64arm::msvcp_ios::access(DirectStreamIO{},self,{sizeof(Size),version},width,op,value);
}
#define IOS_ACCESSORS(ver,prefix) \
    EXPORT Size MEMBER prefix##buffer(Size s){return ios_access<ver,Accessor::Buffer>(s);} \
    EXPORT Size MEMBER prefix##tie(Size s){return ios_access<ver,Accessor::Tie>(s);} \
    EXPORT Size MEMBER prefix##exchange_tie(Size s,Size v){return ios_access<ver,Accessor::ExchangeTie>(s,v);} \
    EXPORT unsigned char MEMBER prefix##fill8(Size s){return ios_access<ver,Accessor::Fill>(s);} \
    EXPORT unsigned char MEMBER prefix##exchange_fill8(Size s,unsigned char c){return ios_access<ver,Accessor::ExchangeFill>(s,c);} \
    EXPORT unsigned short MEMBER prefix##fill16(Size s){return ios_access<ver,Accessor::Fill,2>(s);} \
    EXPORT unsigned short MEMBER prefix##exchange_fill16(Size s,unsigned short c){return ios_access<ver,Accessor::ExchangeFill,2>(s,c);} \
    EXPORT unsigned MEMBER prefix##state(Size s){return ios_access<ver,Accessor::State>(s);} \
    EXPORT unsigned MEMBER prefix##exceptions(Size s){return ios_access<ver,Accessor::Exceptions>(s);} \
    EXPORT bool MEMBER prefix##good(Size s){return ios_access<ver,Accessor::Good>(s);} \
    EXPORT bool MEMBER prefix##eof(Size s){return ios_access<ver,Accessor::Eof>(s);} \
    EXPORT bool MEMBER prefix##fail(Size s){return ios_access<ver,Accessor::Fail>(s);} \
    EXPORT bool MEMBER prefix##bad(Size s){return ios_access<ver,Accessor::Bad>(s);} \
    EXPORT Size MEMBER prefix##valid_pointer(Size s){return ios_access<ver,Accessor::ValidPointer>(s);}
IOS_ACCESSORS(60,guest_ios60_)
#ifdef __i386__
IOS_ACCESSORS(90,guest_ios90_)
#endif
IOS_ACCESSORS(100,guest_ios100_)
#undef IOS_ACCESSORS

// 這兩個入口分別從 VC10、VC12 才有匯出，共用 VC10 之後的欄位版面。
EXPORT void MEMBER guest_ios100_set_buffer(Size s,Size v){ios_access<100,Accessor::SetBuffer>(s,v);}
EXPORT bool MEMBER guest_ios100_valid(Size s){return ios_access<100,Accessor::Valid>(s);}

struct DirectIosFormat : DirectStreamIO {
    static unsigned long long number(Size at,unsigned size){
        return size==4?*reinterpret_cast<const unsigned*>(at):*reinterpret_cast<const unsigned long long*>(at);
    }
    static void put_number(Size at,unsigned size,unsigned long long value){
        if(size==4)*reinterpret_cast<unsigned*>(at)=static_cast<unsigned>(value);
        else *reinterpret_cast<unsigned long long*>(at)=value;
    }
};
EXPORT Size MEMBER guest_stream_count(Size self){
    return x64arm::msvcp_ios::input_count(DirectIosFormat{},self,{sizeof(Size),90});
}
#ifdef __i386__
EXPORT unsigned long long MEMBER guest_stream_count64(Size self){
    return x64arm::msvcp_ios::input_count(DirectIosFormat{},self,{sizeof(Size),100});
}
#endif

template<unsigned version,Accessor op>
static unsigned long long ios_format(Size self,unsigned long long bits=0,unsigned mask=0){
    return x64arm::msvcp_ios::format(DirectIosFormat{},self,{sizeof(Size),version},op,bits,mask);
}
#define IOS_FORMAT(ver,prefix,Count,PrecisionArg) \
    EXPORT unsigned MEMBER prefix##flags(Size s){return ios_format<ver,Accessor::Flags>(s);} \
    EXPORT unsigned MEMBER prefix##exchange_flags(Size s,unsigned v){return ios_format<ver,Accessor::ExchangeFlags>(s,v);} \
    EXPORT unsigned MEMBER prefix##or_flags(Size s,unsigned v){return ios_format<ver,Accessor::OrFlags>(s,v);} \
    EXPORT unsigned MEMBER prefix##mask_flags(Size s,unsigned v,unsigned m){return ios_format<ver,Accessor::MaskFlags>(s,v,m);} \
    EXPORT void MEMBER prefix##unset_flags(Size s,unsigned v){ios_format<ver,Accessor::UnsetFlags>(s,v);} \
    EXPORT Count MEMBER prefix##width(Size s){return ios_format<ver,Accessor::Width>(s);} \
    EXPORT Count MEMBER prefix##exchange_width(Size s,Count v){return ios_format<ver,Accessor::ExchangeWidth>(s,v);} \
    EXPORT Count MEMBER prefix##precision(Size s){return ios_format<ver,Accessor::Precision>(s);} \
    EXPORT Count MEMBER prefix##exchange_precision(Size s,PrecisionArg v){return ios_format<ver,Accessor::ExchangePrecision>(s,v);}
IOS_FORMAT(60,guest_ios60_,__INTPTR_TYPE__,int)
#ifdef __i386__
IOS_FORMAT(90,guest_ios90_,int,int)
#endif
IOS_FORMAT(100,guest_ios100_,long long,long long)
#undef IOS_FORMAT
