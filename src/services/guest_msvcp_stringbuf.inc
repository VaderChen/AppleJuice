#include "msvcp_stringbuf.hpp"
namespace sb=x64arm::msvcp_stringbuf;
template<unsigned owner,class Unit,bool cow> static Size read_stringbuf(Size self,Size output){
    const Size object=self+sb::offset(static_cast<sb::Owner>(owner),sizeof(Size));
    const sb::Buffer<DirectStreamMemory> buffer{stream_cursor<sizeof(Unit),!cow>(object),cow?60U:90U};
    buffer.read(writable_string<Unit,cow>(output));
    return output;
}
#define SBUF_GET(n,klass,unit,cow,Unit) \
    EXPORT Size MEMBER sbuf_##n##_##klass##_##unit(Size self,Size out){return read_stringbuf<n,Unit,cow>(self,out);}
#define SBUF_WIDTHS(n) \
    SBUF_GET(n,cow,d,true,unsigned char) SBUF_GET(n,cow,w,true,unsigned short) \
    SBUF_GET(n,sso,d,false,unsigned char) SBUF_GET(n,sso,w,false,unsigned short)
SBUF_WIDTHS(0) SBUF_WIDTHS(1) SBUF_WIDTHS(2) SBUF_WIDTHS(3)
#define SBUF_PTR(n) EXPORT Size MEMBER sbuf_##n##_ptr(Size self){return self+sb::offset(static_cast<sb::Owner>(n),sizeof(Size));}
SBUF_PTR(1) SBUF_PTR(2) SBUF_PTR(3)
#define SBUF_MODE(v) EXPORT unsigned MEMBER sbuf_mode##v(Size,unsigned open){return sb::mode(v,open);}
SBUF_MODE(60) SBUF_MODE(71) SBUF_MODE(90)
#undef SBUF_MODE
#undef SBUF_PTR
#undef SBUF_WIDTHS
#undef SBUF_GET

extern "C" __declspec(dllimport) unsigned __cdecl GrowStringBuffer(Size,unsigned,unsigned,unsigned);
template<unsigned ver,class Unit> static auto virtual_stringbuf(Size self){
    static constexpr DirectStreamIO memory{};
    return sb::Buffer<DirectStreamIO>{{memory,self,{sizeof(Size),ver!=60},sizeof(Unit)},ver};
}
#define SBUF_VIRTUAL(ver,tag,Unit,Int) \
    EXPORT Int MEMBER sbuf_under##ver##tag(Size self){return static_cast<Int>(virtual_stringbuf<ver,Unit>(self).underflow());} \
    EXPORT Int MEMBER sbuf_back##ver##tag(Size self,Int ch){return static_cast<Int>(virtual_stringbuf<ver,Unit>(self).putback(ch));} \
    EXPORT Int MEMBER sbuf_over##ver##tag(Size self,Int ch){ \
        return static_cast<Int>(virtual_stringbuf<ver,Unit>(self).overflow(ch,[=](unsigned value){return GrowStringBuffer(self,ver,sizeof(Unit),value);}));} \
    EXPORT StreamPosition* MEMBER sbuf_seek##ver##tag(Size self,StreamPosition* result,OldStreamCount off,unsigned dir,unsigned mode){ \
        *result={virtual_stringbuf<ver,Unit>(self).seek(off,dir,mode),0,{0,0}};return result;} \
    EXPORT StreamPosition* MEMBER sbuf_pos##ver##tag(Size self,StreamPosition* result,StreamPosition pos,unsigned mode){ \
        const auto sum=static_cast<Size>(pos.offset)+static_cast<Size>(pos.file_position); \
        *result={virtual_stringbuf<ver,Unit>(self).seek(static_cast<OldStreamCount>(sum),0,mode),0,{0,0}};return result;}
#define SBUF_VIRTUAL_WIDTHS(ver) SBUF_VIRTUAL(ver,d,unsigned char,unsigned) SBUF_VIRTUAL(ver,w,unsigned short,unsigned short)
SBUF_VIRTUAL_WIDTHS(60) SBUF_VIRTUAL_WIDTHS(70) SBUF_VIRTUAL_WIDTHS(90)
#undef SBUF_VIRTUAL_WIDTHS
#undef SBUF_VIRTUAL
