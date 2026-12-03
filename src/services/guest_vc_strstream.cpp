// 使用 Windows C++ ABI 產生虛擬表、虛基底調整與例外展開；基底串流使用各版本既有實作。
#include "msvcp_streambuf_cursor.hpp"
#include "msvcp_streambuf_position.hpp"
#include "msvcp_basic_ios.hpp"
using Size=__SIZE_TYPE__;
using Word=__UINTPTR_TYPE__;
using Count=__INTPTR_TYPE__;
#ifdef _WIN64
using Offset=long long;
#else
using Offset=long;
#endif
void* operator new(Size);
void operator delete(void*) noexcept;
inline void* operator new(Size,void* dst) noexcept { return dst; }

// RTTI 的型別描述位於本映像，對 cached name 的解構仍由同版 CRT 負責。
#ifdef _WIN64
#define INFO_DTOR "??1type_info@@UEAA@XZ"
#else
#define INFO_DTOR "??1type_info@@UAE@XZ"
#endif
extern "C" __declspec(dllimport) void __thiscall destroy_type(void*) asm(INFO_DTOR);
extern "C" void* __thiscall delete_type(void* self,unsigned flags){
    destroy_type(self);
    if(flags&1)::operator delete(self);
    return self;
}
extern "C" const void* const type_vtable[] asm("??_7type_info@@6B@")={reinterpret_cast<const void*>(&delete_type)};
namespace {
constexpr unsigned version=VC_STRSTREAM_VERSION;
constexpr unsigned p=sizeof(void*);
constexpr x64arm::msvcp_streambuf::Layout layout{p,x64arm::msvcp_streambuf::has_lock(version)};
struct Memory {
    using Word=::Word;
    static Word pointer(Word at){return *reinterpret_cast<Word*>(at);}
    static int count(Word at){return *reinterpret_cast<int*>(at);}
    static void put_pointer(Word at,Word v){*reinterpret_cast<Word*>(at)=v;}
    static void put_count(Word at,unsigned v){*reinterpret_cast<unsigned*>(at)=v;}
};
constexpr Memory memory{};
using Cursor=x64arm::msvcp_streambuf::Cursor<Memory>;
Word address(const void* ptr){return reinterpret_cast<Word>(ptr);}
unsigned char& byte(Word at){return *reinterpret_cast<unsigned char*>(at);}
Count text_length(const char* ptr){Count n=0;while(ptr[n])++n;return n;}
}
namespace std {
template<class> struct char_traits {};
class locale;
template<class> class fpos { public: x64arm::msvcp_streambuf::Position value; };
using Position=fpos<int>;
template<class> class _Iosb {int word;};
class ios_base
#if VC_STRSTREAM_VERSION!=60
    : public _Iosb<int>
#endif
{ public: enum seekdir {beg,cur,end}; virtual ~ios_base(); };
#if VC_STRSTREAM_VERSION==60
using Direction=ios_base::seekdir;
using InitCount=int;
#else
using Direction=int;
using InitCount=Count;
#endif
template<class Char,class Traits> class basic_streambuf {
    unsigned char fields[layout.locale()];
public:
    __declspec(dllimport) virtual ~basic_streambuf();
protected:
    __declspec(dllimport) basic_streambuf();
    virtual int overflow(int);
    virtual int pbackfail(int);
#if VC_STRSTREAM_VERSION==60
    __declspec(dllimport) virtual int showmanyc();
#else
    __declspec(dllimport) virtual Count showmanyc();
#endif
    virtual int underflow();
    __declspec(dllimport) virtual int uflow();
    __declspec(dllimport) virtual Count xsgetn(Char*,Count);
#if VC_STRSTREAM_VERSION>=80
    __declspec(dllimport) virtual Count _Xsgetn_s(Char*,Size,Count);
#endif
    __declspec(dllimport) virtual Count xsputn(const Char*,Count);
    virtual Position seekoff(Offset,Direction,int);
    virtual Position seekpos(Position,int);
    __declspec(dllimport) virtual basic_streambuf* setbuf(Char*,Count);
    __declspec(dllimport) virtual int sync();
    __declspec(dllimport) virtual void imbue(const locale&);
};
using Base=basic_streambuf<char,char_traits<char>>;
static_assert(sizeof(Base)==layout.locale()+p);
class strstreambuf: public Base {
    using Alloc=void* (__cdecl *)(Size);
    using Free=void (__cdecl *)(void*);
    Count minimum;
    Word saved_end,high;
    unsigned flags;
    Alloc allocate;
    Free release;
    enum : unsigned {Allocated=1,Constant=2,Dynamic=4,Frozen=8};
    Cursor cursor()const{return {memory,address(this),layout,1};}
    void dispose(Word allocation)const{
        if(release)release(reinterpret_cast<void*>(allocation));
        else ::operator delete(reinterpret_cast<void*>(allocation));
    }
    Word written_end(){const auto at=cursor().next(true);if(at>high)high=at;return high;}
    bool grow();
    void initialize(Count,char*,char*,int);
protected:
    void _Init(InitCount n,char* get,char* put,int mode);
    void _Tidy();
    virtual int overflow(int) override;
    virtual int underflow() override;
    virtual int pbackfail(int) override;
    virtual Position seekoff(Offset,Direction,int) override;
    virtual Position seekpos(Position,int) override;
public:
    strstreambuf(Count n);
    strstreambuf(Alloc a,Free f);
    strstreambuf(char*,Count,char*);
    strstreambuf(const char*,Count);
    strstreambuf(signed char*,Count,signed char*);
    strstreambuf(const signed char*,Count);
    strstreambuf(unsigned char*,Count,unsigned char*);
    strstreambuf(const unsigned char*,Count);
    ~strstreambuf() override;
    void freeze(bool);
    Count pcount()const;
    char* str();
};
static_assert(sizeof(strstreambuf)==sizeof(Base)+6*p);
void strstreambuf::_Init(InitCount n,char* get,char* put,int mode){initialize(n,get,put,mode);}
void strstreambuf::initialize(Count n,char* get,char* put,int mode){
    minimum=32;saved_end=0;flags=mode;allocate=nullptr;release=nullptr;
    if(!get){flags|=Dynamic;high=0;if(n>minimum)minimum=n;return;}
    const Count length=n<0?0x7fffffff:n?Count(n):text_length(get);
    const auto start=address(get),output=address(put);
    high=start+length;
    cursor().set(false,start,start,put?output:high);
    if(put)cursor().set(true,output,output,high);
}
strstreambuf::strstreambuf(Count n){initialize(n,nullptr,nullptr,0);}
strstreambuf::strstreambuf(Alloc a,Free f):strstreambuf(Count(0)){allocate=a;release=f;}
strstreambuf::strstreambuf(char* g,Count n,char* out){initialize(n,g,out,0);}
strstreambuf::strstreambuf(const char* g,Count n){initialize(n,const_cast<char*>(g),nullptr,Constant);}
#define BYTE_CONSTRUCT(type) \
strstreambuf::strstreambuf(type* g,Count n,type* out):strstreambuf(reinterpret_cast<char*>(g),n,reinterpret_cast<char*>(out)){} \
strstreambuf::strstreambuf(const type* g,Count n):strstreambuf(reinterpret_cast<const char*>(g),n){}
BYTE_CONSTRUCT(signed char)
BYTE_CONSTRUCT(unsigned char)
#undef BYTE_CONSTRUCT
void strstreambuf::_Tidy(){
    const auto c=cursor();
    if((flags&(Allocated|Frozen))==Allocated)dispose(c.first(false));
    flags&=~(Allocated|Frozen);
    c.set(false,0,0,0);c.set(true,0,0,0);saved_end=high=0;
}
strstreambuf::~strstreambuf(){_Tidy();}
void strstreambuf::freeze(bool on){
    if(on==bool(flags&Frozen))return;
    const auto c=cursor();
    if(on){saved_end=c.end(true);flags|=Frozen;}
    else flags&=~Frozen;
    c.set(true,c.first(true),c.next(true),on?c.first(false):saved_end);
}
Count strstreambuf::pcount()const{const auto c=cursor();return Count(c.next(true)-c.first(true));}
char* strstreambuf::str(){freeze(true);return reinterpret_cast<char*>(cursor().first(false));}
bool strstreambuf::grow(){
    const auto c=cursor();
    const auto start=c.first(false),capacity=start?c.end(true)-start:0;
    constexpr Word limit=0x7fffffff;
    if(capacity>=limit || minimum>Count(limit))return false;
    Word total=capacity+capacity/2;
    if(total>limit)total=limit;
    if(total<Word(minimum))total=Word(minimum);
    const auto dest=address(allocate?allocate(total) : ::operator new(total));
    if(!dest)return false;
    for(Word i=0;i<capacity;++i)byte(dest+i)=byte(start+i);
    const auto next_get=c.next(false)-start,base_put=c.first(true)-start,next_put=c.next(true)-start;
    const auto extent=written_end()-start;
    const bool owns=flags&Allocated;
    high=dest+extent;
    c.set(false,dest,dest+next_get,high);c.set(true,dest+base_put,dest+next_put,dest+total);
    flags|=Allocated;
    if(owns)dispose(start);
    return true;
}
int strstreambuf::overflow(int ch){
    if(ch==-1)return 0;
    if(flags&Frozen)return -1;
    const auto c=cursor();
    if(c.available(true)<=0 && (!(flags&Dynamic) || (flags&Constant) || !grow()))return -1;
    return byte(c.advance(true,1,false))=static_cast<unsigned char>(ch);
}
int strstreambuf::underflow(){
    const auto c=cursor();
    const auto at=c.next(false);
    if(!at)return -1;
    if(c.available(false)<=0){
        const auto put=c.next(true);
        if(!put || at>=put)return -1;
        c.set(false,c.first(false),at,put);
    }
    return byte(at);
}
int strstreambuf::pbackfail(int ch){
    const auto c=cursor();const auto at=c.next(false);
    if(at<=c.first(false))return -1;
    const auto previous=at-1;
    if(ch!=-1 && (flags&(Constant|Frozen)) && byte(previous)!=static_cast<unsigned char>(ch))return -1;
    c.advance(false,-1,false);
    if(ch==-1)return 0;
    if(!(flags&(Constant|Frozen)))byte(previous)=static_cast<unsigned char>(ch);
    return byte(previous);
}
Position strstreambuf::seekoff(Offset delta,Direction way,int mode){
    const auto c=cursor();
    const auto begin=c.first(false),end=written_end();
    const bool input=(mode&1)&&c.next(false),output=(mode&2)&&c.next(true);
    Position result{{0,-1,{0,0}}};
    if((!input && !output) || end<begin)return result;
    Word length=end-begin,base=0;
    if(way==1){
        if(input && (mode&2))return result;
        base=c.next(!input)-begin;
    }else if(way==2)base=length;
    else if(way!=0)return result;
    Word distance=delta<0?Word(0)-Word(delta):Word(delta);
    if(base>length || (delta<0?distance>base:distance>length-base))return result;
    const Word pos=delta<0?base-distance:base+distance,at=begin+pos;
    if(input)c.set(false,begin,at,c.end(false));
    if(output)c.set(true,at<c.first(true)?begin:c.first(true),at,c.end(true));
    result.value.file_position=static_cast<long long>(pos);
    return result;
}
Position strstreambuf::seekpos(Position input,int mode){
    const auto& v=input.value;
    // 舊 VC Win32 的 streamoff 與轉換狀態均為四位元組，後面的填補可為任意值。
    const auto delta=static_cast<Offset>(v.offset);
    if(delta==-1 && !v.file_position && !v.state[0])return input;
    const auto sum=static_cast<unsigned long long>(delta)+static_cast<unsigned long long>(v.file_position);
    if(sum>static_cast<unsigned long long>(__INTPTR_MAX__))return {{0,-1,{0,0}}};
    return strstreambuf::seekoff(Offset(sum),Direction(0),mode);
}
extern "C" void __thiscall ss_default(strstreambuf* self){new(self) strstreambuf(Count(0));}
#if VC_STRSTREAM_VERSION<80
template<class Char,class Traits> class basic_ios:public ios_base {
    unsigned char opaque[x64arm::msvcp_basic_ios::stride({p,version})-sizeof(ios_base)];
protected: __declspec(dllimport) basic_ios();
public: __declspec(dllimport) virtual ~basic_ios();
};
using Ios=basic_ios<char,char_traits<char>>;
template<class Char,class Traits> class basic_istream:virtual public basic_ios<Char,Traits>{
    Count last_count;
public: __declspec(dllimport) virtual ~basic_istream();
};
template<class Char,class Traits> class basic_ostream:virtual public basic_ios<Char,Traits>{
public:
#if VC_STRSTREAM_VERSION==60
    __declspec(dllimport) basic_ostream(basic_streambuf<Char,Traits>*,bool,bool);
#else
    __declspec(dllimport) basic_ostream(basic_streambuf<Char,Traits>*,bool);
#endif
    __declspec(dllimport) virtual ~basic_ostream();
};
template<class Char,class Traits> class basic_iostream:public basic_istream<Char,Traits>,public basic_ostream<Char,Traits>{
public:
    __declspec(dllimport) basic_iostream(basic_streambuf<Char,Traits>*);
    __declspec(dllimport) virtual ~basic_iostream();
};
class istrstream:public basic_istream<char,char_traits<char>>{strstreambuf buffer; public: ~istrstream() override;};
class ostrstream:public basic_ostream<char,char_traits<char>>{
    strstreambuf buffer;
public:
    ostrstream(char*,Count,int);
    ~ostrstream() override;
};
class strstream:public basic_iostream<char,char_traits<char>>{
    strstreambuf buffer;
public:
    strstream(char*,Count,int);
    ~strstream() override;
};
static_assert(sizeof(Ios)==x64arm::msvcp_basic_ios::stride({p,version}));
static_assert(sizeof(ostrstream)==p+sizeof(strstreambuf)+sizeof(Ios));
static_assert(sizeof(istrstream)==2*p+sizeof(strstreambuf)+sizeof(Ios));
static_assert(sizeof(strstream)==3*p+sizeof(strstreambuf)+sizeof(Ios));
static char* put_start(char* ptr,int mode){return ptr && (mode&8)?ptr+text_length(ptr):ptr;}
ostrstream::ostrstream(char* ptr,Count n,int mode):
#if VC_STRSTREAM_VERSION==60
    basic_ostream(&buffer,false,true),
#else
    basic_ostream(&buffer,false),
#endif
    buffer(ptr,n,put_start(ptr,mode)){}
strstream::strstream(char* ptr,Count n,int mode):basic_iostream(&buffer),buffer(ptr,n,put_start(ptr,mode)){}
istrstream::~istrstream()=default;
ostrstream::~ostrstream()=default;
strstream::~strstream()=default;

// 這些版本先建構內嵌 strstreambuf，base 的 init／widen 回呼已能使用該物件。
#ifdef _WIN64
#define ABI(x,y) y
#else
#define ABI(x,y) x
#endif
#define OLD_BASE(kind) "?$basic_" kind "@DU?$char_traits@D@std@@@std@@"
extern "C" const int out_vb[] asm("??_8ostrstream@std@@7B@");
extern "C" const int both_vb[] asm("??_8strstream@std@@7B?$basic_istream@DU?$char_traits@D@std@@@1@@");
extern "C" const int second_vb[] asm("??_8strstream@std@@7B?$basic_ostream@DU?$char_traits@D@std@@@1@@");
extern "C" const Word out_vt[] asm("??_7ostrstream@std@@6B@"),both_vt[] asm("??_7strstream@std@@6B@");
extern "C" __declspec(dllimport) void __thiscall ios_init(void*) asm("??0" OLD_BASE("ios") ABI("IAE@XZ","IEAA@XZ"));
extern "C" __declspec(dllimport) void __thiscall ios_destroy(void*) asm("??1" OLD_BASE("ios") ABI("UAE@XZ","UEAA@XZ"));
extern "C" __declspec(dllimport) void __thiscall both_init(void*,Base*,int)
    asm("??0" OLD_BASE("iostream") ABI("QAE@PAV","QEAA@PEAV") "?$basic_streambuf@DU?$char_traits@D@std@@@1@@Z");
#if VC_STRSTREAM_VERSION==60
extern "C" __declspec(dllimport) void __thiscall out_init(void*,Base*,bool,bool,int)
    asm("??0" OLD_BASE("ostream") ABI("QAE@PAV","QEAA@PEAV") "?$basic_streambuf@DU?$char_traits@D@std@@@1@_N1@Z");
#else
extern "C" __declspec(dllimport) void __thiscall out_init(void*,Base*,bool,int)
    asm("??0" OLD_BASE("ostream") "QAE@PAV?$basic_streambuf@DU?$char_traits@D@std@@@1@_N@Z");
#endif
template<bool Both> static void* construct_outer(void* self,char* ptr,Count n,int mode,int owns){
    auto* root=static_cast<unsigned char*>(self);
    if(owns){
        *reinterpret_cast<const int**>(root)=Both?both_vb:out_vb;
        if(Both)*reinterpret_cast<const int**>(root+2*p)=second_vb;
    }
    auto* ios=root+(*reinterpret_cast<const int**>(root))[1];
    if(owns)ios_init(ios);
    struct Unwind{
        void* ios;
        strstreambuf* member;
        ~Unwind(){if(member)member->~strstreambuf();if(ios)ios_destroy(ios);}
    } unwind{owns?ios:nullptr,nullptr};
    auto* buf=new(root+(Both?3*p:p))strstreambuf(ptr,n,put_start(ptr,mode));
    unwind.member=buf;
    if(Both)both_init(root,buf,0);
    else{
#if VC_STRSTREAM_VERSION==60
        out_init(root,buf,false,true,0);
#else
        out_init(root,buf,false,0);
#endif
    }
    *reinterpret_cast<const Word**>(ios)=Both?both_vt:out_vt;
    unwind.member=nullptr;unwind.ios=nullptr;
    return root;
}
extern "C" void* __thiscall outer_output(void* s,char* ptr,Count n,int mode,int own){return construct_outer<false>(s,ptr,n,mode,own);}
extern "C" void* __thiscall outer_both(void* s,char* ptr,Count n,int mode,int own){return construct_outer<true>(s,ptr,n,mode,own);}
#undef OLD_BASE
#undef ABI
#endif
}
// 舊版虛擬刪除槽的 bit 1 代表陣列，cookie 緊鄰首個完整物件。
// 虛基底的 this 先轉回完整物件，才以完整步距反向解構各元素。
template<class T,Size Adjustment=0> static void* dispose_stream(void* self,unsigned flags){
    auto* first=reinterpret_cast<T*>(address(self)-Adjustment);
    void* allocation=first;
    if(flags&2){
        auto* count=reinterpret_cast<Size*>(first)-1;
        allocation=count;
        for(Size n=*count;n;--n)first[n-1].T::~T();
    }else first->T::~T();
    if(flags&3)::operator delete(allocation);
    return first;
}
extern "C" void* __thiscall vector_buffer(void* ptr,unsigned flags){return dispose_stream<std::strstreambuf>(ptr,flags);}
#if VC_STRSTREAM_VERSION<80
#define STREAM_DISPOSE(type) extern "C" void* __thiscall vector_##type(void* ptr,unsigned flags){ \
    return dispose_stream<std::type,sizeof(std::type)-sizeof(std::Ios)>(ptr,flags);}
STREAM_DISPOSE(istrstream)
STREAM_DISPOSE(ostrstream)
STREAM_DISPOSE(strstream)
#undef STREAM_DISPOSE
#endif
extern "C" __declspec(dllimport) __declspec(noreturn) void runtime_terminate() asm("?terminate@@YAXXZ");
extern "C" __declspec(noreturn) void __std_terminate(){runtime_terminate();}
