#include "msvcp_streambuf_position.hpp"

using StreamPosition=x64arm::msvcp_streambuf::Position;
template<unsigned slot,class Result,class... Args>
static Result stream_vtable_call(Size self,Args... args){
    const Size table=*reinterpret_cast<const Size*>(self);
    const auto target=reinterpret_cast<const Size*>(table)[slot];
    using Method=Result (MEMBER *)(Size,Args...);
    return reinterpret_cast<Method>(target)(self,args...);
}
template<unsigned ver,unsigned slot,class Result,class... Args>
static Result stream_virtual(Size self,Args... args){
    return stream_vtable_call<x64arm::msvcp_streambuf::virtual_slot(ver,slot),Result>(self,args...);
}

// 基底沒有實際裝置；衍生類別的公開入口由客體虛擬表派送。回傳區與 this 是不同的引數。
EXPORT int MEMBER guest_stream_sync(Size){return 0;}
EXPORT Size MEMBER guest_stream_setbuf64(Size self,Size,long long){return self;}
EXPORT StreamPosition* MEMBER guest_stream_seekoff64(Size,StreamPosition* out,long long,int,int){
    *out=x64arm::msvcp_streambuf::invalid_position;return out;
}
EXPORT StreamPosition* MEMBER guest_stream_seekpos(Size,StreamPosition* out,StreamPosition,int){
    *out=x64arm::msvcp_streambuf::invalid_position;return out;
}
#if defined(__i386__)
using OldStreamCount=int;
EXPORT Size MEMBER guest_stream_setbuf32(Size self,Size,int){return self;}
EXPORT StreamPosition* MEMBER guest_stream_seekoff32(Size,StreamPosition* out,int,int,int){
    *out=x64arm::msvcp_streambuf::invalid_position;return out;
}
#else
using OldStreamCount=long long;
#endif

#define STREAM_POSITION(ver,Count) \
    EXPORT int MEMBER guest_stream_pos##ver##_sync(Size self){return stream_virtual<ver,13,int>(self);} \
    EXPORT Size MEMBER guest_stream_pos##ver##_setbuf(Size self,Size area,Count count){ \
        return stream_virtual<ver,12,Size>(self,area,count);} \
    EXPORT StreamPosition* MEMBER guest_stream_pos##ver##_seekoff(Size self,StreamPosition* out,Count off,int dir,int mode){ \
        return stream_virtual<ver,10,StreamPosition*>(self,out,off,dir,mode);} \
    EXPORT StreamPosition* MEMBER guest_stream_pos##ver##_seekpos(Size self,StreamPosition* out,StreamPosition pos,int mode){ \
        return stream_virtual<ver,11,StreamPosition*>(self,out,pos,mode);}
STREAM_POSITION(60,OldStreamCount)
STREAM_POSITION(90,OldStreamCount)
STREAM_POSITION(100,long long)
#undef STREAM_POSITION

// VC6 另有 short 版公開簽章；虛擬方法接收提升後的有號 int。
EXPORT StreamPosition* MEMBER guest_stream_pos60_seekoff_short(Size self,StreamPosition* out,OldStreamCount off,short dir,short mode){
    return stream_virtual<60,10,StreamPosition*>(self,out,off,int(dir),int(mode));
}
EXPORT StreamPosition* MEMBER guest_stream_pos60_seekpos_short(Size self,StreamPosition* out,StreamPosition pos,short mode){
    return stream_virtual<60,11,StreamPosition*>(self,out,pos,int(mode));
}
