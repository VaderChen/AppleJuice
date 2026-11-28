// 游標操作只讀寫客體物件或被綁定的外部欄位，無須離開 resident AOT。
#include "msvcp_streambuf_cursor.hpp"
struct DirectStreamMemory {
    using Word=Size;
    static Word pointer(Word at){return *reinterpret_cast<const Word*>(at);}
    static void put_pointer(Word at,Word value){*reinterpret_cast<Word*>(at)=value;}
    static int count(Word at){return *reinterpret_cast<const int*>(at);}
    static void put_count(Word at,unsigned value){*reinterpret_cast<unsigned*>(at)=value;}
};
template<unsigned width,bool lock> static auto stream_cursor(Size self){
    static constexpr DirectStreamMemory memory{};
    return x64arm::msvcp_streambuf::Cursor<DirectStreamMemory>{memory,self,{sizeof(Size),lock},width};
}
#define STREAM_CURSOR(prefix,width,lock) \
    EXPORT Size MEMBER prefix##eback(Size s){return stream_cursor<width,lock>(s).first(false);} \
    EXPORT Size MEMBER prefix##gptr(Size s){return stream_cursor<width,lock>(s).next(false);} \
    EXPORT Size MEMBER prefix##egptr(Size s){return stream_cursor<width,lock>(s).end(false);} \
    EXPORT Size MEMBER prefix##pbase(Size s){return stream_cursor<width,lock>(s).first(true);} \
    EXPORT Size MEMBER prefix##pptr(Size s){return stream_cursor<width,lock>(s).next(true);} \
    EXPORT Size MEMBER prefix##epptr(Size s){return stream_cursor<width,lock>(s).end(true);} \
    EXPORT void MEMBER prefix##gbump(Size s,int delta){stream_cursor<width,lock>(s).advance(false,delta,false);} \
    EXPORT void MEMBER prefix##pbump(Size s,int delta){stream_cursor<width,lock>(s).advance(true,delta,false);} \
    EXPORT void MEMBER prefix##setg(Size s,Size first,Size next,Size last){stream_cursor<width,lock>(s).set(false,first,next,last);} \
    EXPORT void MEMBER prefix##setp(Size s,Size first,Size last){stream_cursor<width,lock>(s).set(true,first,first,last);} \
    EXPORT void MEMBER prefix##setp_next(Size s,Size first,Size next,Size last){stream_cursor<width,lock>(s).set(true,first,next,last);} \
    EXPORT Size MEMBER prefix##get_dec(Size s){return stream_cursor<width,lock>(s).advance(false,-1,true);} \
    EXPORT Size MEMBER prefix##get_inc(Size s){return stream_cursor<width,lock>(s).advance(false,1,false);} \
    EXPORT Size MEMBER prefix##get_preinc(Size s){return stream_cursor<width,lock>(s).advance(false,1,true);} \
    EXPORT Size MEMBER prefix##put_inc(Size s){return stream_cursor<width,lock>(s).advance(true,1,false);} \
    EXPORT long long MEMBER prefix##get_avail64(Size s){return stream_cursor<width,lock>(s).available(false);} \
    EXPORT long long MEMBER prefix##put_avail64(Size s){return stream_cursor<width,lock>(s).available(true);} \
    EXPORT void MEMBER prefix##reset(Size s){stream_cursor<width,lock>(s).reset();} \
    EXPORT void MEMBER prefix##bind(Size s,Size ga,Size gn,Size gc,Size pa,Size pn,Size pc){ \
        auto cursor=stream_cursor<width,lock>(s);cursor.bind(false,ga,gn,gc);cursor.bind(true,pa,pn,pc);}
STREAM_CURSOR(guest_buf_D_,1,false)
STREAM_CURSOR(guest_buf_W_,2,false)
STREAM_CURSOR(guest_locked_buf_D_,1,true)
STREAM_CURSOR(guest_locked_buf_W_,2,true)
#undef STREAM_CURSOR
#ifdef __i386__
#define STREAM_AVAIL32(prefix,width) \
    EXPORT int MEMBER prefix##get_avail32(Size s){return stream_cursor<width,true>(s).available(false);} \
    EXPORT int MEMBER prefix##put_avail32(Size s){return stream_cursor<width,true>(s).available(true);}
STREAM_AVAIL32(guest_locked_buf_D_,1)
STREAM_AVAIL32(guest_locked_buf_W_,2)
#undef STREAM_AVAIL32
#endif

// 交換可見的緩衝區欄位及 locale，保留原物件的間接槽、鎖與虛擬表。
EXPORT void MEMBER guest_stream_swap(Size self,Size rhs){stream_cursor<1,false>(self).swap(stream_cursor<1,false>(rhs));}
EXPORT void MEMBER guest_stream_base_lock(Size){}
EXPORT void MEMBER guest_stream_base_imbue(Size,Size){}
template<unsigned field> static Size stream_getloc(Size self,Size out){
    const auto cursor=stream_cursor<1,false>(self);
    const auto holder=cursor.slot(cursor.layout.locale());
    const auto impl=DirectStreamMemory::pointer(holder+field*sizeof(Size));
    if constexpr(field)DirectStreamMemory::put_pointer(out,0);
    DirectStreamMemory::put_pointer(out+field*sizeof(Size),impl);
    using RefMethod=void (MEMBER *)(Size);
    const auto table=DirectStreamMemory::pointer(impl);
    reinterpret_cast<RefMethod>(DirectStreamMemory::pointer(table+sizeof(Size)))(impl);
    return out;
}
EXPORT Size MEMBER guest_stream_getloc12(Size self,Size out){return stream_getloc<0>(self,out);}
EXPORT Size MEMBER guest_stream_getloc14(Size self,Size out){return stream_getloc<1>(self,out);}
