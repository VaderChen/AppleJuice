#include "msvcp_streambuf_io.hpp"

struct DirectStreamIO : DirectStreamMemory {
    static unsigned read_unit(Word at,unsigned width){
        return width==1?*reinterpret_cast<const unsigned char*>(at):*reinterpret_cast<const unsigned short*>(at);
    }
    static void write_unit(Word at,unsigned width,unsigned value){
        if(width==1)*reinterpret_cast<unsigned char*>(at)=static_cast<unsigned char>(value);
        else *reinterpret_cast<unsigned short*>(at)=static_cast<unsigned short>(value);
    }
    static void move(Word dst,Word src,Word bytes){move_guest_bytes(dst,src,bytes);}
};

template<unsigned ver,class Unit,class Int,class Count> struct GuestStreamIO {
    static constexpr Int eof=static_cast<Int>(-1);
    static auto buffer(Size self){
        static constexpr DirectStreamIO memory{};
        return x64arm::msvcp_streambuf::BufferedIO<DirectStreamIO>{
            {memory,self,{sizeof(Size),x64arm::msvcp_streambuf::has_lock(ver)},sizeof(Unit)}};
    }
    static Count available(Size self){
        const auto n=buffer(self).cursor.available(false);
        if(n>0)return static_cast<Count>(n);
        if constexpr(ver==60)return stream_virtual<ver,5,int>(self);
        return stream_virtual<ver,5,Count>(self);
    }
    static Int get(Size self){
        const auto io=buffer(self);
        return io.cursor.available(false)>0?static_cast<Int>(io.peek()):stream_virtual<ver,6,Int>(self);
    }
    static Int bump(Size self){
        const auto io=buffer(self);
        return io.cursor.available(false)>0?static_cast<Int>(io.take()):stream_virtual<ver,7,Int>(self);
    }
    static Int next(Size self){
        const auto io=buffer(self);
        if(io.cursor.available(false)>1)return static_cast<Int>(io.read(io.cursor.advance(false,1,true)));
        return bump(self)==eof?eof:get(self);
    }
    static void discard(Size self){
        const auto io=buffer(self);
        if(io.cursor.available(false)>0)io.cursor.advance(false,1,false);
        else (void)stream_virtual<ver,7,Int>(self);
    }
    static Int back(Size self,bool match,Unit c){
        unsigned value;
        if(buffer(self).putback(match,c,value))return static_cast<Int>(value);
        return stream_virtual<ver,4,Int>(self,match?static_cast<Int>(c):eof);
    }
    static Int put(Size self,Unit c){
        const auto io=buffer(self);
        if(io.cursor.available(true)<=0)return stream_virtual<ver,3,Int>(self,static_cast<Int>(c));
        io.put(c);return static_cast<Int>(c);
    }
    static Int uflow(Size self){
        if(stream_virtual<ver,6,Int>(self)==eof)return eof;
        return static_cast<Int>(buffer(self).take());
    }
    template<bool output> static Count transfer(Size self,Size external,Count count){
        const auto io=buffer(self);
        Count done=0;
        while(done<count){
            const Size at=external+static_cast<Size>(done)*sizeof(Unit);
            if(const auto n=io.copy_buffered(output,at,static_cast<unsigned long long>(count-done))){
                done+=static_cast<Count>(n);
            }else{
                if constexpr(output){
                    if(stream_virtual<ver,3,Int>(self,static_cast<Int>(io.read(at)))==eof)break;
                }else{
                    const auto c=stream_virtual<ver,7,Int>(self);
                    if(c==eof)break;
                    DirectStreamIO::write_unit(at,sizeof(Unit),static_cast<unsigned>(c));
                }
                ++done;
            }
        }
        return done;
    }
    static Count secure_read(Size self,Size dst,Size capacity,Count count){
        if(count<=0)return 0;
        const Count limit=static_cast<unsigned long long>(count)>capacity?static_cast<Count>(capacity):count;
        return transfer<false>(self,dst,limit);
    }
    static Count xsgetn(Size self,Size dst,Count count){
        if constexpr(ver==90)return stream_vtable_call<7,Count>(self,dst,~Size{0},count);
        return transfer<false>(self,dst,count);
    }
};
EXPORT int MEMBER guest_io_empty_d(Size){return -1;}
EXPORT unsigned short MEMBER guest_io_empty_w(Size){return 0xffff;}
EXPORT int MEMBER guest_io_reject_d(Size,int){return -1;}
EXPORT unsigned short MEMBER guest_io_reject_w(Size,unsigned short){return 0xffff;}
EXPORT long long MEMBER guest_io_show64(Size){return 0;}
EXPORT int MEMBER guest_io_show32(Size){return 0;}

#define STREAM_IO(ver,prefix,unit,integer,count) \
    using prefix##IO=GuestStreamIO<ver,unit,integer,count>; \
    EXPORT count MEMBER prefix##in_avail(Size s){return prefix##IO::available(s);} \
    EXPORT integer MEMBER prefix##sgetc(Size s){return prefix##IO::get(s);} \
    EXPORT integer MEMBER prefix##sbumpc(Size s){return prefix##IO::bump(s);} \
    EXPORT integer MEMBER prefix##snextc(Size s){return prefix##IO::next(s);} \
    EXPORT void MEMBER prefix##stossc(Size s){prefix##IO::discard(s);} \
    EXPORT integer MEMBER prefix##sungetc(Size s){return prefix##IO::back(s,false,0);} \
    EXPORT integer MEMBER prefix##sputbackc(Size s,unit c){return prefix##IO::back(s,true,c);} \
    EXPORT integer MEMBER prefix##sputc(Size s,unit c){return prefix##IO::put(s,c);} \
    EXPORT integer MEMBER prefix##uflow(Size s){return prefix##IO::uflow(s);} \
    EXPORT count MEMBER prefix##sgetn(Size s,Size p,count n){return stream_virtual<ver,8,count>(s,p,n);} \
    EXPORT count MEMBER prefix##sputn(Size s,Size p,count n){return stream_virtual<ver,9,count>(s,p,n);} \
    EXPORT count MEMBER prefix##xsgetn(Size s,Size p,count n){return prefix##IO::xsgetn(s,p,n);} \
    EXPORT count MEMBER prefix##xsputn(Size s,Size p,count n){return prefix##IO::template transfer<true>(s,p,n);}
#define STREAM_IO_UNITS(ver,count) \
    STREAM_IO(ver,guest_io##ver##d_,unsigned char,int,count) \
    STREAM_IO(ver,guest_io##ver##w_,unsigned short,unsigned short,count)
STREAM_IO_UNITS(60,OldStreamCount)
#if defined(__i386__)
STREAM_IO_UNITS(70,OldStreamCount)
#endif
STREAM_IO_UNITS(90,OldStreamCount)
STREAM_IO_UNITS(100,long long)
STREAM_IO_UNITS(110,long long)
#undef STREAM_IO_UNITS
#undef STREAM_IO
#define SECURE_IO(prefix) \
    EXPORT OldStreamCount MEMBER prefix##get_safe(Size s,Size p,Size cap,OldStreamCount n){ \
        return stream_vtable_call<7,OldStreamCount>(s,p,cap,n);} \
    EXPORT OldStreamCount MEMBER prefix##read_safe(Size s,Size p,Size cap,OldStreamCount n){ \
        return prefix##IO::secure_read(s,p,cap,n);}
SECURE_IO(guest_io90d_)
SECURE_IO(guest_io90w_)
#undef SECURE_IO
