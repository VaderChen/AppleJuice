#include "msvcp_fstream_slots.hpp"
#include "msvcp_ios_state.hpp"
#include "msvcp_stringbuf.hpp"
#define EXPORT extern "C" __declspec(dllexport)
#ifdef __i386__
#define MEMBER __attribute__((thiscall))
#else
#define MEMBER
#endif
using Address=__UINTPTR_TYPE__;
using namespace x64arm;
using Owner=msvcp_stringbuf::Owner;
using Method=msvcp_fstream::Method;

EXPORT __attribute__((section(".rdata"))) const volatile Address fstream_members[msvcp_fstream::raise_slot+1]{};
namespace {
struct Memory {
    using Word=Address;
    static Word pointer(Address p){return *reinterpret_cast<const Word*>(p);}
    static void put_pointer(Address p,Word n){*reinterpret_cast<Word*>(p)=n;}
    static int count(Address p){return *reinterpret_cast<const int*>(p);}
    static void put_count(Address p,unsigned n){*reinterpret_cast<unsigned*>(p)=n;}
};
static void update(Address stream,unsigned version,msvcp_ios::Change action,Address bits){
    // vbtable 位移為有號 DWORD，包含衍生物件將虛擬基底置於前方的情形。
    const auto offset=Memory::count(Memory::pointer(stream)+4);
    const auto ios=stream+static_cast<Address>(offset);
    const auto state=msvcp_ios::change_state(Memory{},ios,{sizeof(Address),version},action,bits);
    if(state.exception){
        using Raise=void (__cdecl *)(unsigned,unsigned,unsigned);
        reinterpret_cast<Raise>(fstream_members[msvcp_fstream::raise_slot])(version,state.exception,0);
    }
}
template<Method op> __attribute__((noinline)) void attach(Address stream,Address path,int mode,int share,
                                                          Owner owner,unsigned version,unsigned slot){
    const auto buffer=stream+msvcp_stringbuf::offset(owner,sizeof(Address));
    const Address method=fstream_members[slot];
    Address result;
    if constexpr(op==Method::Close){
        result=reinterpret_cast<Address (MEMBER *)(Address)>(method)(buffer);
    }else{
        mode|=owner==Owner::Input?1:owner==Owner::Output?2:0;
        if constexpr(op==Method::Shared || op==Method::WideShared)
            result=reinterpret_cast<Address (MEMBER *)(Address,Address,int,int)>(method)(buffer,path,mode,share);
        else if constexpr(op==Method::Short)
            result=reinterpret_cast<Address (MEMBER *)(Address,Address,short)>(method)(buffer,path,static_cast<short>(mode));
        else result=reinterpret_cast<Address (MEMBER *)(Address,Address,int)>(method)(buffer,path,mode);
    }
    if(!result)update(stream,version,msvcp_ios::Change::SetStream,2);
    else if constexpr(op!=Method::Close)update(stream,version,msvcp_ios::Change::ClearStream,0);
}
}
#define CALL(op,s,path,mode,share,o,v,r,k) attach<Method::op>(s,path,mode,share,Owner::o,v,msvcp_fstream::slot(r,k,Method::op))
#define BASE(v,r,k,p,o) \
    EXPORT void MEMBER p##file_close##v##_##k(Address s){CALL(Close,s,0,0,0,o,v,r,k);} \
    EXPORT void MEMBER p##file_open_a##v##_##k(Address s,Address path,int mode){CALL(Open,s,path,mode,0,o,v,r,k);}
#define OLD(v,r,k,p,o) BASE(v,r,k,p,o) \
    EXPORT void MEMBER p##file_open_short##v##_##k(Address s,Address path,short mode){CALL(Short,s,path,mode,0,o,v,r,k);}
#define SHARE(v,r,k,p,o) BASE(v,r,k,p,o) \
    EXPORT void MEMBER p##file_open_a_share##v##_##k(Address s,Address path,int mode,int share){CALL(Shared,s,path,mode,share,o,v,r,k);}
#define WIDE(v,r,k,p,o) SHARE(v,r,k,p,o) \
    EXPORT void MEMBER p##file_open_w##v##_##k(Address s,Address path,int mode){CALL(Wide,s,path,mode,0,o,v,r,k);} \
    EXPORT void MEMBER p##file_open_w_share##v##_##k(Address s,Address path,int mode,int share){CALL(WideShared,s,path,mode,share,o,v,r,k);}
#define OWNERS(f,v,r,k) f(v,r,k,out_,Output) f(v,r,k,in_,Input) f(v,r,k,both_,Both)
#define UNITS(f,v,r) OWNERS(f,v,r,0) OWNERS(f,v,r,1) OWNERS(f,v,r,2)
OWNERS(OLD,60,0,0) OWNERS(OLD,60,0,1)
#if defined(__i386__)
UNITS(BASE,70,1) UNITS(SHARE,71,2)
#endif
UNITS(WIDE,80,3) UNITS(WIDE,90,4)

#include "msvcp_filebuf_layout.hpp"
EXPORT __attribute__((section(".rdata"))) const volatile Address file_lifetime_members[msvcp_fstream::ios_assign_slot+2]{};
namespace {
using Life=msvcp_fstream::Life;
enum class Construction {Empty,Borrow,Bare,Copy,Assign};
template<unsigned ver,unsigned row,unsigned k> struct FileLifetime {
    static constexpr msvcp_filebuf::Layout layout{ver,sizeof(Address),k?2U:1U};
    Address self;
    static Address service(Life op){return file_lifetime_members[msvcp_fstream::life_slot(row,k,op)];}
    using Unary=Address (MEMBER *)(Address);
    using Binary=Address (MEMBER *)(Address,Address);
    using Destructor=void (MEMBER *)(Address);
    static void embedded_locale(Address object,bool destroy){
        if constexpr(ver==70){
            const auto location=object+layout.file()-sizeof(Address);
            if(destroy)reinterpret_cast<Destructor>(file_lifetime_members[msvcp_fstream::locale_dtor_slot])(location);
            else reinterpret_cast<Unary>(file_lifetime_members[msvcp_fstream::locale_ctor_slot])(location);
        }
    }
    void copy_members(Address rhs)const{
        // VC6 的隱式複製按成員保留 FILE、所有權、轉碼及放回字元；基底自行處理 locale。
        auto copy=[&](unsigned off,auto* type){
            *reinterpret_cast<decltype(type)>(self+off)=*reinterpret_cast<decltype(type)>(rhs+off);
        };
        const auto ptr=static_cast<Address*>(nullptr);const auto byte=static_cast<unsigned char*>(nullptr);
        const auto word=static_cast<unsigned*>(nullptr);
        copy(layout.codecvt(),ptr);copy(layout.codecvt()+sizeof(Address),word);
        if constexpr(k)copy(layout.putback(),static_cast<unsigned short*>(nullptr));else copy(layout.putback(),byte);
        copy(layout.wrote()-sizeof(Address),ptr);copy(layout.wrote(),byte);copy(layout.state(),word);
        copy(layout.owned(),byte);copy(layout.file(),ptr);
    }
    template<Construction op> Address construct(Address arg=0)const{
        if constexpr(op==Construction::Assign){
            if(self!=arg){reinterpret_cast<Binary>(service(Life::BaseAssign))(self,arg);copy_members(arg);}
        }else{
            if constexpr(op==Construction::Copy)reinterpret_cast<Binary>(service(Life::BaseCopy))(self,arg);
            else reinterpret_cast<Unary>(service(Life::Base))(self);
            Memory::put_pointer(self,service(Life::Table));
            embedded_locale(self,false);
            if constexpr(op==Construction::Copy)copy_members(arg);
            else if constexpr(op!=Construction::Bare){
                using Init=void (MEMBER *)(Address,Address,unsigned);
                reinterpret_cast<Init>(service(Life::Init))(self,op==Construction::Borrow?arg:0,0);
            }
        }
        return self;
    }
    Address destroy(unsigned flags)const{
        if(!(flags&2))Memory::put_pointer(self,service(Life::Table));
        if((flags&3) || (*reinterpret_cast<const unsigned char*>(self+layout.owned()) && Memory::pointer(self+layout.file()))){
            using Destroy=Address (__cdecl *)(Address,unsigned,unsigned,unsigned);
            return reinterpret_cast<Destroy>(file_lifetime_members[msvcp_fstream::destroy_slot])(self,ver,k,flags);
        }
        embedded_locale(self,true);
        reinterpret_cast<Destructor>(service(Life::BaseDestroy))(self);
        return self;
    }
};
}
// VC6 各非虛擬基底的成員指定與內嵌 filebuf 共用同一組常駐入口。
template<Owner owner,unsigned k> static Address assign_file_stream(Address self,Address source){
    if(self==source)return self;
    const auto ios=[](Address stream){return stream+static_cast<Address>(Memory::count(Memory::pointer(stream)+4));};
    using Assign=Address (MEMBER *)(Address,Address);
    reinterpret_cast<Assign>(file_lifetime_members[msvcp_fstream::ios_assign_slot+k])(ios(self),ios(source));
    if constexpr(owner!=Owner::Output)Memory::put_pointer(self+sizeof(Address),Memory::pointer(source+sizeof(Address)));
    constexpr unsigned at=msvcp_stringbuf::offset(owner,sizeof(Address));
    FileLifetime<60,0,k>{self+at}.template construct<Construction::Assign>(source+at);
    return self;
}
#define STREAM_ASSIGN(o,i,k) EXPORT Address MEMBER fs_assign##i##_##k(Address s,Address rhs){return assign_file_stream<Owner::o,k>(s,rhs);}
STREAM_ASSIGN(Output,1,0) STREAM_ASSIGN(Output,1,1)
STREAM_ASSIGN(Input,2,0) STREAM_ASSIGN(Input,2,1)
STREAM_ASSIGN(Both,3,0) STREAM_ASSIGN(Both,3,1)
#undef STREAM_ASSIGN
#define FILE_LIFE(v,r,k) \
    EXPORT void MEMBER fs_unbase##v##_##k(Address ios){ \
        constexpr unsigned size=msvcp_filebuf::file_offset(v,sizeof(Address))+sizeof(Address); \
        FileLifetime<v,r,k>{ios-size}.destroy(0); \
    } \
    EXPORT Address MEMBER fb_default##v##_##k(Address s){return FileLifetime<v,r,k>{s}.template construct<Construction::Empty>();} \
    EXPORT Address MEMBER fb_borrow##v##_##k(Address s,Address f){return FileLifetime<v,r,k>{s}.template construct<Construction::Borrow>(f);} \
    EXPORT Address MEMBER fb_bare##v##_##k(Address s,int){return FileLifetime<v,r,k>{s}.template construct<Construction::Bare>();} \
    EXPORT void MEMBER fb_destroy##v##_##k(Address s){FileLifetime<v,r,k>{s}.destroy(0);} \
    EXPORT Address MEMBER fb_delete##v##_##k(Address s,unsigned flags){return FileLifetime<v,r,k>{s}.destroy(flags);}
#define FILE_COPY(k) FILE_LIFE(60,0,k) \
    EXPORT Address MEMBER fb_copy60_##k(Address s,Address source){return FileLifetime<60,0,k>{s}.template construct<Construction::Copy>(source);} \
    EXPORT Address MEMBER fb_assign60_##k(Address s,Address source){return FileLifetime<60,0,k>{s}.template construct<Construction::Assign>(source);}
#define LIFE_UNITS(v,r) FILE_LIFE(v,r,0) FILE_LIFE(v,r,1) FILE_LIFE(v,r,2)
FILE_COPY(0) FILE_COPY(1)
#if defined(__i386__)
LIFE_UNITS(70,1) LIFE_UNITS(71,2)
#endif
LIFE_UNITS(80,3) LIFE_UNITS(90,4)
#undef LIFE_UNITS
#undef FILE_COPY
#undef FILE_LIFE
