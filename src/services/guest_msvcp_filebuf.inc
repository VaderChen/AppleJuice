#include "msvcp_filebuf_layout.hpp"
#include "msvcp_streambuf_position.hpp"

EXPORT __attribute__((section(".rdata"))) const volatile Address file_codecvt_lookup[6]{};
template<unsigned row,unsigned kind> static void imbue_file_codecvt(Address buffer,Address locale){
    using Lookup=Address (__cdecl *)(Address,unsigned);
    const auto facet=reinterpret_cast<Lookup>(file_codecvt_lookup[row])(locale,kind);
    if constexpr(row==0){
        const auto slot=FacetLookupMemory::pointer(FacetLookupMemory::pointer(facet)+sizeof(Address));
        const auto trivial=reinterpret_cast<bool (MEMBER *)(Address)>(slot)(facet);
        x64arm::msvcp_filebuf::set_codecvt(FacetLookupMemory{},buffer,facet,trivial,{sizeof(Address),false});
    }else reinterpret_cast<void (MEMBER *)(Address,Address)>(file_codecvt_lookup[5])(buffer,facet);
}
#define FILE_CVT60(k) EXPORT void MEMBER file_cvt60_##k(Address buf){ \
    imbue_file_codecvt<0,k>(buf,buf+x64arm::msvcp_streambuf::Layout{sizeof(Address),false}.locale());}
#define FILE_CVT(v,r,k) EXPORT void MEMBER file_cvt##v##_##k(Address buf,Address loc){imbue_file_codecvt<r,k>(buf,loc);}
#define FILE_WIDTHS(v,r) FILE_CVT(v,r,0) FILE_CVT(v,r,1) FILE_CVT(v,r,2)
FILE_CVT60(0) FILE_CVT60(1)
EXPORT void MEMBER file_imbue60_0(Address s,Address l){imbue_file_codecvt<0,0>(s,l);}
EXPORT void MEMBER file_imbue60_1(Address s,Address l){imbue_file_codecvt<0,1>(s,l);}
#if defined(__i386__)
FILE_WIDTHS(70,1) FILE_WIDTHS(71,2)
#endif
FILE_WIDTHS(80,3) FILE_WIDTHS(90,4)
#undef FILE_WIDTHS
#undef FILE_CVT
#undef FILE_CVT60

// 前兩格是 CRT 服務，其後按 DLL、字元特化連到該版本的 _Init。
EXPORT __attribute__((section(".rdata"))) const volatile Address file_buffering[17]{};
template<unsigned ver,unsigned row,unsigned k> static Address file_set_buffer(Address self,Address data,Size count){
    constexpr auto offset=x64arm::msvcp_filebuf::file_offset(ver,sizeof(Address));
    const auto load_file=[&]{return FacetLookupMemory::pointer(self+offset);};
    const Address file=load_file();
    using Set=int (__cdecl *)(Address,Address,int,Size);
    if(!file || reinterpret_cast<Set>(file_buffering[0])(file,data,!data && !count?4:0,count*(k?2:1)))return 0;
    using Init=void (MEMBER *)(Address,Address,unsigned);
    reinterpret_cast<Init>(file_buffering[2+3*row+k])(self,load_file(),1);
    return self;
}
template<unsigned ver,class Int> static int file_sync_buffer(Address self){
    const auto at=self+x64arm::msvcp_filebuf::file_offset(ver,sizeof(Address));
    if(!FacetLookupMemory::pointer(at))return 0;
    const Address table=FacetLookupMemory::pointer(self);
    const Address overflow=FacetLookupMemory::pointer(table+x64arm::msvcp_streambuf::virtual_slot(ver,3)*sizeof(Address));
    constexpr auto eof=static_cast<Int>(-1);
    if(reinterpret_cast<Int (MEMBER *)(Address,Int)>(overflow)(self,eof)==eof)return 0;
    const int status=reinterpret_cast<int (__cdecl *)(Address)>(file_buffering[1])(FacetLookupMemory::pointer(at));
    return status<0?-1:0;
}
#define FILE_IO(v,r,k,Int) \
    EXPORT Address MEMBER file_set##v##_##k(Address self,Address buf,Size n){return file_set_buffer<v,r,k>(self,buf,n);} \
    EXPORT int MEMBER file_sync##v##_##k(Address self){return file_sync_buffer<v,Int>(self);}
#define FILE_IO_UNITS(v,r) FILE_IO(v,r,0,int) FILE_IO(v,r,1,unsigned short) FILE_IO(v,r,2,unsigned short)
FILE_IO(60,0,0,int) FILE_IO(60,0,1,unsigned short)
#if defined(__i386__)
FILE_IO_UNITS(70,1) FILE_IO_UNITS(71,2)
#endif
FILE_IO_UNITS(80,3) FILE_IO_UNITS(90,4)
#undef FILE_IO_UNITS
#undef FILE_IO

EXPORT __attribute__((section(".rdata"))) const volatile Address file_input_services[5]{};
template<unsigned ver,class Unit,class Int> struct FileInput {
    static constexpr x64arm::msvcp_filebuf::Layout layout{ver,sizeof(Address),sizeof(Unit)};
    static constexpr Int eof=static_cast<Int>(-1);
    Address self;
    FacetLookupMemory mem;
    auto cursor()const{return x64arm::msvcp_streambuf::Cursor<FacetLookupMemory>{mem,self,layout.buffer(),sizeof(Unit)};}
    Address file()const{return mem.pointer(self+layout.file());}
    template<class Method> Method member(unsigned slot)const{
        return reinterpret_cast<Method>(mem.pointer(mem.pointer(self)+x64arm::msvcp_streambuf::virtual_slot(ver,slot)*sizeof(Address)));
    }
    Int peek()const{
        auto g=cursor();
        if(g.available(false)>0)return *reinterpret_cast<const Unit*>(g.next(false));
        const Int ch=member<Int (MEMBER *)(Address)>(7)(self);
        return ch==eof?eof:member<Int (MEMBER *)(Address,Int)>(4)(self,ch);
    }
    Int get()const{
        const auto stream=file();
        if(!stream)return eof;
        auto g=cursor();
        if(g.available(false)>0)return *reinterpret_cast<const Unit*>(g.advance(false,1,false));
        if(mem.pointer(self+layout.codecvt())){
            // 已消耗的暫存碼元不能成為下一次從檔案取字後的回退位置。
            const auto slot=self+layout.putback();
            if(g.first(false)==slot && g.next(false)==slot+sizeof(Unit))g.set(false,0,0,0);
            using Convert=unsigned (__cdecl *)(Address,unsigned,unsigned);
            return static_cast<Int>(reinterpret_cast<Convert>(file_input_services[4])(self,ver,sizeof(Unit)));
        }
        return static_cast<Int>(reinterpret_cast<Int (__cdecl *)(Address)>(file_input_services[sizeof(Unit)==2])(stream));
    }
    Int back(Int ch)const{
        const auto stream=file();
        if(!stream)return eof;
        auto g=cursor();
        const auto current=g.next(false);
        if(current>g.first(false) && (ch==eof || *reinterpret_cast<const Unit*>(current-sizeof(Unit))==ch)){
            g.advance(false,-1,true);
            return ch==eof?0:ch;
        }
        if(ch==eof)return eof;
        if(!mem.pointer(self+layout.codecvt()))
            return reinterpret_cast<Int (__cdecl *)(Int,Address)>(file_input_services[2+(sizeof(Unit)==2)])(ch,stream);
        const auto slot=self+layout.putback();
        if(current==slot)return eof;
        *reinterpret_cast<Unit*>(slot)=static_cast<Unit>(ch);
        g.set(false,slot,slot,slot+sizeof(Unit));
        return ch;
    }
};
#define FILE_INPUT(v,k,Unit,Int) \
    EXPORT Int MEMBER file_peek##v##_##k(Address self){return FileInput<v,Unit,Int>{self,{}}.peek();} \
    EXPORT Int MEMBER file_get##v##_##k(Address self){return FileInput<v,Unit,Int>{self,{}}.get();} \
    EXPORT Int MEMBER file_back##v##_##k(Address self,Int ch){return FileInput<v,Unit,Int>{self,{}}.back(ch);}
#define FILE_INPUT_WIDTHS(v) FILE_INPUT(v,0,unsigned char,int) FILE_INPUT(v,1,unsigned short,unsigned short)
FILE_INPUT_WIDTHS(60)
#if defined(__i386__)
FILE_INPUT_WIDTHS(70) FILE_INPUT_WIDTHS(71)
#endif
FILE_INPUT_WIDTHS(80) FILE_INPUT_WIDTHS(90)
#undef FILE_INPUT_WIDTHS
#undef FILE_INPUT

EXPORT __attribute__((section(".rdata"))) const volatile Address file_output_services[4]{};
namespace {
struct FileEncoding {
    Address facet_cell,file_cell,state;
    unsigned char* wrote;
    Address first,last;
    bool finishing;
    bool write(Address data,Size length)const{
        using Write=Size (__cdecl *)(Address,Size,Size,Address);
        return !length || reinterpret_cast<Write>(file_output_services[2])(data,1,length,FacetLookupMemory::pointer(file_cell))==length;
    }
    Address method(Address facet,unsigned index)const{
        return FacetLookupMemory::pointer(FacetLookupMemory::pointer(facet)+index*sizeof(Address));
    }
};
enum EncodingResult { Failed,Complete,NeedSpace };
}
// 小型暫存直接在客體堆疊上使用。擴容後接續同一個狀態和未消耗的來源範圍。
EXPORT int __cdecl encode_file_bytes(FileEncoding* ctx,Address data,Size capacity){
    for(;;){
        const Address facet=FacetLookupMemory::pointer(ctx->facet_cell);
        if(!facet)return Failed;
        Address next=ctx->first,end=data;
        int status;
        if(ctx->finishing){
            using Unshift=int (MEMBER *)(Address,Address,Address,Address,Address*);
            status=reinterpret_cast<Unshift>(ctx->method(facet,6))(facet,ctx->state,data,data+capacity,&end);
        }else{
            using Out=int (MEMBER *)(Address,Address,Address,Address,Address*,Address,Address,Address*);
            status=reinterpret_cast<Out>(ctx->method(facet,5))(facet,ctx->state,ctx->first,ctx->last,&next,data,data+capacity,&end);
        }
        if(status==3)return ctx->finishing || ctx->write(ctx->first,ctx->last-ctx->first)?Complete:Failed;
        if((status!=0 && status!=1) || end<data || end-data>capacity ||
           (next!=ctx->first && next!=ctx->last))return Failed;
        const auto produced=end-data;
        if(!ctx->write(data,produced))return Failed;
        const bool consumed=next!=ctx->first;
        if(!ctx->finishing && (consumed || produced))*ctx->wrote=1;
        ctx->first=next;
        if(status==0 && (ctx->finishing || next==ctx->last))return Complete;
        if(!produced && !consumed)return status==1?NeedSpace:Failed;
    }
}
static bool encode_file(FileEncoding& ctx){
    unsigned char bytes[32];
    const auto result=encode_file_bytes(&ctx,reinterpret_cast<Address>(bytes),sizeof(bytes));
    if(result!=NeedSpace)return result==Complete;
    const auto facet=FacetLookupMemory::pointer(ctx.facet_cell);
    if(!facet)return false;
    using Maximum=int (MEMBER *)(Address);
    const int capacity=reinterpret_cast<Maximum>(ctx.method(facet,2))(facet);
    if(capacity<=static_cast<int>(sizeof(bytes)))return false;
    using WithBuffer=int (__cdecl *)(FileEncoding*,Size);
    return reinterpret_cast<WithBuffer>(file_output_services[3])(&ctx,static_cast<Size>(capacity))==Complete;
}
template<unsigned ver,class Unit,class Int> struct FileOutput {
    static constexpr x64arm::msvcp_filebuf::Layout layout{ver,sizeof(Address),sizeof(Unit)};
    static constexpr Int eof=static_cast<Int>(-1);
    Address self;
    FileEncoding encoding()const{
        return {self+layout.codecvt(),self+layout.file(),self+layout.state(),
            reinterpret_cast<unsigned char*>(self+layout.wrote()),0,0,false};
    }
    Int put(Int ch)const{
        auto ctx=encoding();
        const Address file=FacetLookupMemory::pointer(ctx.file_cell);
        if(!file)return eof;
        if(ch==eof)return 0;
        Unit raw=static_cast<Unit>(ch);
        if(!FacetLookupMemory::pointer(ctx.facet_cell)){
            using Put=Int (__cdecl *)(Int,Address);
            return reinterpret_cast<Put>(file_output_services[sizeof(Unit)==2])(raw,file);
        }
        ctx.first=reinterpret_cast<Address>(&raw);ctx.last=ctx.first+sizeof(raw);
        return encode_file(ctx)?ch:eof;
    }
    bool finish()const{
        auto ctx=encoding();
        if(!*ctx.wrote || !FacetLookupMemory::pointer(ctx.facet_cell))return true;
        const auto flush=[&]{
            const auto table=FacetLookupMemory::pointer(self);
            const auto slot=FacetLookupMemory::pointer(table+x64arm::msvcp_streambuf::virtual_slot(ver,3)*sizeof(Address));
            return reinterpret_cast<Int (MEMBER *)(Address,Int)>(slot)(self,eof)!=eof;
        };
        if(!flush())return false;
        ctx.finishing=true;
        if(!encode_file(ctx))return false;
        *ctx.wrote=0;
        return flush();
    }
};
#define FILE_PUT(v,k,Unit,Int) EXPORT Int MEMBER file_put##v##_##k(Address self,Int ch){return FileOutput<v,Unit,Int>{self}.put(ch);}
#define FILE_END(v,k,Unit,Int) EXPORT bool MEMBER file_end##v##_##k(Address self){return FileOutput<v,Unit,Int>{self}.finish();}
#define FILE_WRITE(v,k,Unit,Int) FILE_PUT(v,k,Unit,Int) FILE_END(v,k,Unit,Int)
#define FILE_WRITE_WIDTHS(v) FILE_WRITE(v,0,unsigned char,int) FILE_WRITE(v,1,unsigned short,unsigned short)
FILE_PUT(60,0,unsigned char,int) FILE_PUT(60,1,unsigned short,unsigned short)
#if defined(__i386__)
FILE_WRITE_WIDTHS(70) FILE_WRITE_WIDTHS(71)
#endif
FILE_WRITE_WIDTHS(80) FILE_WRITE_WIDTHS(90)
#undef FILE_WRITE_WIDTHS
#undef FILE_WRITE
#undef FILE_END
#undef FILE_PUT

EXPORT __attribute__((section(".rdata"))) const volatile Address file_position_services[4]{};
namespace {
using FilePosition=x64arm::msvcp_streambuf::Position;
using FileOffset=__INTPTR_TYPE__;
using SeekFile=int (__cdecl *)(Address,long long,int);
using ReadPosition=int (__cdecl *)(Address,long long*);
using SetPosition=int (__cdecl *)(Address,const long long*);
using DecodedPosition=bool (__cdecl *)(Address,Address,Address,unsigned,FilePosition*);

template<unsigned ver,class Unit,class Int> struct FileSeek {
    static constexpr x64arm::msvcp_filebuf::Layout layout{ver,sizeof(Address),sizeof(Unit)};
    Address self;
    FacetLookupMemory mem;
    auto cursor()const{return x64arm::msvcp_streambuf::Cursor<FacetLookupMemory>{mem,self,layout.buffer(),sizeof(Unit)};}
    Address stream()const{return mem.pointer(self+layout.file());}
    unsigned& state()const{return *reinterpret_cast<unsigned*>(self+layout.state());}
    bool ready()const{
        if(!stream())return false;
        if constexpr(ver==60)return true;
        else return FileOutput<ver,Unit,Int>{self}.finish();
    }
    void clear_putback()const{
        const auto g=cursor();
        if(g.first(false)==self+layout.putback())g.set(false,0,0,0);
    }
    FilePosition relative(FileOffset delta,int origin)const{
        constexpr auto invalid=x64arm::msvcp_streambuf::invalid_position;
        if(static_cast<unsigned>(origin)>2 || !ready())return invalid;
        const Address file=stream();
        FilePosition pos{0,0,{state(),0}};
        const auto saved=reinterpret_cast<DecodedPosition>(file_position_services[3]);
        const auto read_position=reinterpret_cast<ReadPosition>(file_position_services[1]);
        const bool putback=origin==1 && cursor().next(false)==self+layout.putback();
        if(putback && read_position(file,&pos.file_position))return invalid;
        if(putback && saved(self,file,mem.pointer(self+layout.codecvt()),state(),&pos)){
            if(!delta)return pos;
            if(__builtin_add_overflow(pos.file_position,static_cast<long long>(delta),&pos.file_position) ||
               pos.file_position<0 || reinterpret_cast<SetPosition>(file_position_services[2])(file,&pos.file_position))
                return invalid;
            state()=pos.state[0];
        }else{
            const bool move=origin!=1 || delta!=0;
            if(move && reinterpret_cast<SeekFile>(file_position_services[0])(file,delta,origin))return invalid;
            if((move || !putback) && read_position(file,&pos.file_position))return invalid;
            if(!move)return pos;
        }
        clear_putback();return pos;
    }
    FilePosition absolute(FilePosition pos)const{
        constexpr auto invalid=x64arm::msvcp_streambuf::invalid_position;
        // VC6～VC9 的 Win32 streamoff 只有低 DWORD 有效，fpos_t 仍保有完整 64 位元。
        const auto delta=static_cast<FileOffset>(pos.offset);
        long long destination;
        if(!ready() || __builtin_add_overflow(pos.file_position,static_cast<long long>(delta),&destination) ||
           destination<0 || reinterpret_cast<SetPosition>(file_position_services[2])(stream(),&destination))return invalid;
        state()=pos.state[0];clear_putback();
        return {0,destination,{state(),0}};
    }
};
}
#define FILE_SEEK(v,k,Unit,Int) \
    EXPORT FilePosition* MEMBER file_seekoff##v##_##k(Address self,FilePosition* out,FileOffset off,int origin,int){ \
        *out=FileSeek<v,Unit,Int>{self,{}}.relative(off,origin);return out;} \
    EXPORT FilePosition* MEMBER file_seekpos##v##_##k(Address self,FilePosition* out,FilePosition pos,int){ \
        *out=FileSeek<v,Unit,Int>{self,{}}.absolute(pos);return out;}
#define FILE_SEEK_WIDTHS(v) FILE_SEEK(v,0,unsigned char,int) FILE_SEEK(v,1,unsigned short,unsigned short)
FILE_SEEK_WIDTHS(60)
#if defined(__i386__)
FILE_SEEK_WIDTHS(70) FILE_SEEK_WIDTHS(71)
#endif
FILE_SEEK_WIDTHS(80) FILE_SEEK_WIDTHS(90)
#undef FILE_SEEK_WIDTHS
#undef FILE_SEEK

EXPORT __attribute__((section(".rdata"))) const volatile Address file_attachment_services[4]{};
template<unsigned ver,unsigned row,unsigned kind> struct FileAttachment {
    static constexpr x64arm::msvcp_filebuf::Layout layout{ver,sizeof(Address),kind?2U:1U};
    Address self;
    Address stream()const{return FacetLookupMemory::pointer(self+layout.file());}
    void initialize(Address file,unsigned reason)const{
        using Init=void (MEMBER *)(Address,Address,unsigned);
        reinterpret_cast<Init>(file_buffering[2+3*row+kind])(self,file,reason);
    }
    Address open(Address path,int mode,int share,bool wide)const{
        if(stream())return 0;
        using Open=Address (__cdecl *)(Address,int,int);
        const auto file=reinterpret_cast<Open>(file_attachment_services[wide])(path,mode,share);
        if(!file)return 0;
        initialize(file,1);
        const auto locale=self+layout.buffer().locale();
        imbue_file_codecvt<row,kind>(self,ver==60?locale:FacetLookupMemory::pointer(locale));
        return self;
    }
    static bool MEMBER finish(Address buffer){
        if constexpr(kind)return FileOutput<ver,unsigned short,unsigned short>{buffer}.finish();
        else return FileOutput<ver,unsigned char,int>{buffer}.finish();
    }
    Address close()const{
        if(!stream())return 0;
        bool success=true;
        if(*reinterpret_cast<const unsigned char*>(self+layout.wrote()) && FacetLookupMemory::pointer(self+layout.codecvt())){
            using Finish=bool (__cdecl *)(Address,unsigned,unsigned,decltype(&finish));
            success=reinterpret_cast<Finish>(file_attachment_services[3])(self,ver,kind,finish);
        }
        using Close=int (__cdecl *)(Address);
        const auto status=reinterpret_cast<Close>(file_attachment_services[2])(stream());
        initialize(0,2);
        return success && status==0?self:0;
    }
};
#define FILE_ATTACH(v,r,k) \
    EXPORT Address MEMBER file_close##v##_##k(Address s){return FileAttachment<v,r,k>{s}.close();} \
    EXPORT Address MEMBER file_open_a##v##_##k(Address s,Address path,int mode){return FileAttachment<v,r,k>{s}.open(path,mode,0x40,false);}
#define FILE_SHARE(v,r,k) \
    EXPORT Address MEMBER file_open_a_share##v##_##k(Address s,Address path,int mode,int share){return FileAttachment<v,r,k>{s}.open(path,mode,share,false);}
#define FILE_VC6(k) FILE_ATTACH(60,0,k) \
    EXPORT Address MEMBER file_open_short60_##k(Address s,Address path,short mode){return FileAttachment<60,0,k>{s}.open(path,mode,0x40,false);}
#define FILE_WIDE(v,r,k) FILE_ATTACH(v,r,k) FILE_SHARE(v,r,k) \
    EXPORT Address MEMBER file_open_w##v##_##k(Address s,Address path,int mode){return FileAttachment<v,r,k>{s}.open(path,mode,0x40,true);} \
    EXPORT Address MEMBER file_open_w_share##v##_##k(Address s,Address path,int mode,int share){return FileAttachment<v,r,k>{s}.open(path,mode,share,true);}
FILE_VC6(0) FILE_VC6(1)
#if defined(__i386__)
FILE_ATTACH(70,1,0) FILE_ATTACH(70,1,1) FILE_ATTACH(70,1,2)
FILE_ATTACH(71,2,0) FILE_SHARE(71,2,0) FILE_ATTACH(71,2,1) FILE_SHARE(71,2,1) FILE_ATTACH(71,2,2) FILE_SHARE(71,2,2)
#endif
FILE_WIDE(80,3,0) FILE_WIDE(80,3,1) FILE_WIDE(80,3,2)
FILE_WIDE(90,4,0) FILE_WIDE(90,4,1) FILE_WIDE(90,4,2)
#undef FILE_WIDE
#undef FILE_VC6
#undef FILE_SHARE
#undef FILE_ATTACH
