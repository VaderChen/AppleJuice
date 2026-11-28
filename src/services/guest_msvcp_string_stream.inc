// 自由函式的串流本體。sentry 的鎖、tie、例外與 unitbuf 由共用串流服務處理。
template<unsigned ver,class Unit,class Int> struct StringStreamField {
    using IO=GuestStreamIO<ver,Unit,Int,OldStreamCount>;
    static constexpr x64arm::msvcp_ios::Layout layout{sizeof(Size),ver};
    static bool space(Size facet,Unit c,short mask=8){
        if constexpr(sizeof(Unit)==1){
            const auto masks=*reinterpret_cast<const short* const*>(facet+2*sizeof(Size)+8);
            return (masks[c]&mask)!=0;
        }else return stream_vtable_call<2,bool>(facet,mask,c);
    }
    static Size padding(Size ios,Size length){
        const auto width=*reinterpret_cast<const OldStreamCount*>(ios+layout.width());
        return width>0 && static_cast<Size>(width)>length?static_cast<Size>(width)-length:0;
    }
    static unsigned put_field(Size ios,Size value,Size length,Size padding,bool scalar){
        const auto buf=*reinterpret_cast<const Size*>(ios+layout.buffer());
        const auto fill=[&]{
            while(padding){
                if(IO::put(buf,*reinterpret_cast<const Unit*>(ios+layout.fill()))==IO::eof)return false;
                --padding;
            }
            return true;
        };
        const bool left=(*reinterpret_cast<const unsigned*>(ios+layout.flags())&0x1c0U)==0x40U;
        bool good=left || fill();
        if(good && scalar)good=IO::put(buf,static_cast<Unit>(value))!=IO::eof;
        else if(good)good=stream_virtual<ver,9,OldStreamCount>(buf,value,static_cast<OldStreamCount>(length))==static_cast<OldStreamCount>(length);
        if(good && left)good=fill();
        *reinterpret_cast<OldStreamCount*>(ios+layout.width())=0;
        return good?0U:4U;
    }
    static unsigned insert(Size ios,Size string){
        const auto field=writable_string<Unit,ver==60>(string);
        return put_field(ios,field.data(),field.size(),padding(ios,field.size()),false);
    }
    static unsigned read_field(Size ios,Unit* dest,Size facet,Size* used){
        const Size buf=*reinterpret_cast<const Size*>(ios+layout.buffer());
        if(!used){
            const auto c=IO::bump(buf);
            if(c==IO::eof)return 3;
            *dest=static_cast<Unit>(c);
            return 0;
        }
        auto& width=*reinterpret_cast<OldStreamCount*>(ios+layout.width());
        const Size capacity=width>0?static_cast<Size>(width):(~Size{0}>>1);
        unsigned state=0;
        auto c=IO::get(buf);
        while(*used<capacity-1){
            if(c==IO::eof){state=1;break;}
            // VC6 將內嵌 NUL 當一般碼元，後續 CRT 會將它留在輸入區。
            if(space(facet,static_cast<Unit>(c),0x48) || (ver!=60 && !c))break;
            dest[(*used)++]=static_cast<Unit>(c);
            c=IO::next(buf);
        }
        dest[*used]=0;
        width=0;
        return *used?state:state|2U;
    }
    static unsigned extract(Size ios,Size string,Size facet,unsigned line,Unit delimiter){
        auto& width=*reinterpret_cast<OldStreamCount*>(ios+layout.width());
        const auto buf=*reinterpret_cast<const Size*>(ios+layout.buffer());
        const auto field=writable_string<Unit,ver==60>(string);
        Int c=0;
        if(!line && (*reinterpret_cast<const unsigned*>(ios+layout.flags())&1U)){
            c=IO::get(buf);
            while(c!=IO::eof && space(facet,static_cast<Unit>(c)))c=IO::next(buf);
            if(c==IO::eof){width=0;return 3;}
        }
        field.assign_fill(0,0);
        const Size maximum=field.maximum();
        const Size count=!line && width>0 && static_cast<Size>(width)<maximum?static_cast<Size>(width):maximum;
        c=IO::get(buf);
        unsigned flags=0;
        bool extracted=false;
        for(Size used=0;;){
            if(c==IO::eof){flags|=1;break;}
            if(line && static_cast<Unit>(c)==delimiter){IO::discard(buf);extracted=true;break;}
            if(used==count){if(line)flags|=2;break;}
            if(!line && space(facet,static_cast<Unit>(c)))break;
            field.push(static_cast<Unit>(c));extracted=true;
            if(++used==count && !line){IO::discard(buf);break;}
            c=IO::next(buf);
        }
        if(!line)width=0;
        return extracted?flags:flags|2U;
    }
};
template<class Unit> static Size text_length(const Unit* text){
    Size n=0;while(text[n])++n;return n;
}
EXPORT Size __cdecl str_putlengthd(const unsigned char* text){return text_length(text);}
EXPORT Size __cdecl str_putlengthw(const unsigned short* text){return text_length(text);}
#define STRING_FIELD(ver,tag,Unit,Int) \
    EXPORT unsigned __cdecl str_put##ver##tag(Size ios,Size string){return StringStreamField<ver,Unit,Int>::insert(ios,string);} \
    EXPORT unsigned __cdecl str_putraw##ver##tag(Size ios,Size value,Size length,Size padding,bool scalar){ \
        using Field=StringStreamField<ver,Unit,Int>;return Field::put_field(ios,value,length,scalar?Field::padding(ios,1):padding,scalar);} \
    EXPORT unsigned __cdecl str_getraw##ver##tag(Size ios,Unit* dest,Size facet,Size* used){return StringStreamField<ver,Unit,Int>::read_field(ios,dest,facet,used);} \
    EXPORT unsigned __cdecl str_get##ver##tag(Size ios,Size string,Size facet,unsigned line,Unit delim){return StringStreamField<ver,Unit,Int>::extract(ios,string,facet,line,delim);}
#define STRING_WIDTHS(ver) STRING_FIELD(ver,d,unsigned char,int) STRING_FIELD(ver,w,unsigned short,unsigned short)
STRING_WIDTHS(60) STRING_WIDTHS(70) STRING_WIDTHS(71) STRING_WIDTHS(80) STRING_WIDTHS(90)
#undef STRING_WIDTHS
#undef STRING_FIELD

template<class IO,class Unit>
static unsigned consume_whitespace(Size buffer,Size facet,Size classifier,short mask){
    using Classify=bool (MEMBER *)(Size,short,Unit);
    const auto is=reinterpret_cast<Classify>(classifier);
    for(auto c=IO::get(buffer);c!=IO::eof;c=IO::next(buffer))
        if(!is(facet,mask,static_cast<Unit>(c)))return 0;
    return 1;
}
#define WS_BODY(ver,kind,unit) \
    EXPORT unsigned __cdecl ws_consume##ver##kind(Size buffer,Size facet,Size classifier,short mask){ \
        return consume_whitespace<guest_io##ver##kind##_IO,unit>(buffer,facet,classifier,mask); \
    }
#define WS_UNITS(ver) WS_BODY(ver,d,unsigned char) WS_BODY(ver,w,unsigned short)
WS_UNITS(60)
#if defined(__i386__)
WS_UNITS(70)
#endif
WS_UNITS(90)
WS_UNITS(100)
WS_UNITS(110)
#undef WS_UNITS
#undef WS_BODY

// 依客體 CRT 與字元特化連結成員，widen 可透過串流自己的 facet 改寫換行。
EXPORT __attribute__((section(".rdata"))) const volatile Size ostream_members[7][3][3]{};
namespace {
template<unsigned Version> struct OstreamProfile;
#define NUM_BASE_PROFILE(ver,row) template<> struct OstreamProfile<ver>{static constexpr unsigned index=row;};
#include "msvcp_num_base_profiles.inc"
#undef NUM_BASE_PROFILE
template<unsigned Version,unsigned Kind,unsigned Op,class Unit> void* output_manip(void* stream){
    const auto& members=ostream_members[OstreamProfile<Version>::index][Kind];
    if constexpr(Op!=2){
        Unit c{};
        if constexpr(Op==0){
            const auto table=*static_cast<const int* const*>(stream);
            auto* ios=static_cast<unsigned char*>(stream)+table[1];
            c=reinterpret_cast<Unit (MEMBER *)(void*,char)>(members[2])(ios,'\n');
        }
        reinterpret_cast<void* (MEMBER *)(void*,Unit)>(members[0])(stream,c);
    }
    if constexpr(Op!=1)reinterpret_cast<void* (MEMBER *)(void*)>(members[1])(stream);
    return stream;
}
}
#define OUTPUT_MANIPS(ver,k,Unit) \
    EXPORT void* __cdecl output_endl##ver##_##k(void* s){return output_manip<ver,k,0,Unit>(s);} \
    EXPORT void* __cdecl output_ends##ver##_##k(void* s){return output_manip<ver,k,1,Unit>(s);} \
    EXPORT void* __cdecl output_flush##ver##_##k(void* s){return output_manip<ver,k,2,Unit>(s);}
#define OUTPUT_WIDTHS(ver) OUTPUT_MANIPS(ver,0,char) OUTPUT_MANIPS(ver,1,unsigned short) OUTPUT_MANIPS(ver,2,unsigned short)
OUTPUT_MANIPS(60,0,char) OUTPUT_MANIPS(60,1,unsigned short)
#if defined(__i386__)
OUTPUT_WIDTHS(70) OUTPUT_WIDTHS(71)
#endif
OUTPUT_WIDTHS(80) OUTPUT_WIDTHS(90) OUTPUT_WIDTHS(100) OUTPUT_WIDTHS(110)
#undef OUTPUT_WIDTHS
#undef OUTPUT_MANIPS

// 只處理已在 get area 內的碼元。第一個分隔或 EOF 碼元留給 sentry 的狀態流程處理。
template<bool copy,class Unit> static unsigned scan_input_span(Unit* out,const Unit* in,unsigned size,unsigned delimiter){
    unsigned n=0;
    while(n<size){
        const Unit c=in[n];
        if(c==delimiter || (sizeof(Unit)==2 && c==static_cast<Unit>(-1)))break;
        if constexpr(copy)out[n]=c;
        ++n;
    }
    return n;
}
EXPORT unsigned __cdecl input_span_d(unsigned char* out,const unsigned char* in,unsigned size,unsigned delimiter){
    return scan_input_span<true>(out,in,size,delimiter);
}
EXPORT unsigned __cdecl input_span_w(unsigned short* out,const unsigned short* in,unsigned size,unsigned delimiter){
    return scan_input_span<true>(out,in,size,delimiter);
}

// 低兩位區分繼續、已取走分隔字元、已取走 EOF。高位是實際推進的碼元數。
template<class Unit> static unsigned long long ignore_input_span(const Unit* in,unsigned size,unsigned delimiter){
    const unsigned before=scan_input_span<false>(static_cast<Unit*>(nullptr),in,size,delimiter);
    if(before==size)return static_cast<unsigned long long>(size)<<2;
    const bool eof=sizeof(Unit)==2 && in[before]==static_cast<Unit>(-1);
    return (static_cast<unsigned long long>(before+1)<<2)|(eof?2U:1U);
}
EXPORT unsigned long long __cdecl input_span_ignore_d(const unsigned char* in,unsigned size,unsigned delimiter){
    return ignore_input_span(in,size,delimiter);
}
EXPORT unsigned long long __cdecl input_span_ignore_w(const unsigned short* in,unsigned size,unsigned delimiter){
    return ignore_input_span(in,size,delimiter);
}

// 公開前置與收尾直接檢查 basic_ios；涉及客體例外、tie 或 facet 時回到相同版本的宿主服務。
EXPORT __attribute__((section(".rdata"))) const volatile Size prefix_services[9][3][3]{};
EXPORT void MEMBER prefix_done(Size){}
template<unsigned ver,unsigned op>
static __attribute__((noinline)) bool stream_prefix(Size self,bool noskip,const volatile Size* services){
    constexpr x64arm::msvcp_ios::Layout layout{sizeof(Size),ver};
    const auto ios=self+(*reinterpret_cast<const int* const*>(self))[1];
    const bool good=!*reinterpret_cast<const unsigned*>(ios+layout.state());
    if constexpr(op==2){
        if(good && (*reinterpret_cast<const unsigned*>(ios+layout.flags())&2))
            reinterpret_cast<void (MEMBER *)(Size)>(services[2])(self);
        return false;
    }else{
        if(good){
            const Size tie=*reinterpret_cast<const Size*>(ios+layout.tie());
            if constexpr(op==1){
                if(!tie || tie==self)return true;
            }else if(!tie && (noskip || !(*reinterpret_cast<const unsigned*>(ios+layout.flags())&1)))return true;
        }else if constexpr(op==1)return false;
        if constexpr(op==1)return reinterpret_cast<bool (MEMBER *)(Size)>(services[1])(self);
        else return reinterpret_cast<bool (MEMBER *)(Size,bool)>(services[0])(self,noskip);
    }
}
#define PREFIX_MEMBERS(ver,row,k) \
    EXPORT bool MEMBER prefix_in##ver##_##k(Size s,bool noskip){return stream_prefix<ver,0>(s,noskip,prefix_services[row][k]);} \
    EXPORT bool MEMBER prefix_out##ver##_##k(Size s){return stream_prefix<ver,1>(s,false,prefix_services[row][k]);} \
    EXPORT void MEMBER prefix_sync##ver##_##k(Size s){stream_prefix<ver,2>(s,false,prefix_services[row][k]);}
#define PREFIX_WIDTHS(ver,row) PREFIX_MEMBERS(ver,row,0) PREFIX_MEMBERS(ver,row,1) PREFIX_MEMBERS(ver,row,2)
PREFIX_MEMBERS(60,0,0) PREFIX_MEMBERS(60,0,1)
#if defined(__i386__)
PREFIX_WIDTHS(70,1) PREFIX_WIDTHS(71,2)
#endif
PREFIX_WIDTHS(80,3) PREFIX_WIDTHS(90,4) PREFIX_WIDTHS(100,5)
PREFIX_WIDTHS(110,6) PREFIX_WIDTHS(120,7) PREFIX_WIDTHS(140,8)
#undef PREFIX_WIDTHS
#undef PREFIX_MEMBERS

#include "msvcp_filebuf_layout.hpp"
#include "msvcp_stringbuf.hpp"
template<unsigned version,unsigned owner> static bool file_is_open(Size self){
    constexpr auto member=x64arm::msvcp_stringbuf::offset(static_cast<x64arm::msvcp_stringbuf::Owner>(owner),sizeof(Size));
    constexpr auto file=x64arm::msvcp_filebuf::file_offset(version,sizeof(Size));
    return *reinterpret_cast<const Size*>(self+member+file)!=0;
}
#define FILE_OPEN(v,i) EXPORT bool MEMBER fb_open##v##_##i(Size self){return file_is_open<v,i>(self);}
#define FILE_OWNERS(v) FILE_OPEN(v,0) FILE_OPEN(v,1) FILE_OPEN(v,2) FILE_OPEN(v,3)
FILE_OWNERS(60)
#if defined(__i386__)
FILE_OWNERS(70) FILE_OWNERS(71)
#endif
FILE_OWNERS(90)
#undef FILE_OWNERS
#undef FILE_OPEN

EXPORT __attribute__((section(".rdata"))) const volatile Size fb_states[5][3]{};
template<unsigned ver,unsigned width> static __attribute__((noinline)) void init_filebuf(Size self,Size file,unsigned reason,Size state){
    const DirectStreamIO mem{};
    x64arm::msvcp_filebuf::initialize(mem,self,file,reason,static_cast<unsigned>(mem.count(state)),{ver,sizeof(Size),width});
}
#define FILE_INIT(v,row,k,w) EXPORT void MEMBER fb_init##v##_##k(Size self,Size file,unsigned reason){init_filebuf<v,w>(self,file,reason,fb_states[row][k]);}
#define FILE_UNITS(v,row) FILE_INIT(v,row,0,1) FILE_INIT(v,row,1,2) FILE_INIT(v,row,2,2)
FILE_INIT(60,0,0,1) FILE_INIT(60,0,1,2)
#if defined(__i386__)
FILE_UNITS(70,1) FILE_UNITS(71,2)
#endif
FILE_UNITS(80,3) FILE_UNITS(90,4)
#undef FILE_UNITS
#undef FILE_INIT
