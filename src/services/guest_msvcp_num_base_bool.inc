// boolalpha 的名稱由 numpunct 虛擬方法提供，長度可能含有 NUL。數字形式保留 long 多載的覆寫契約。
EXPORT __attribute__((section(".rdata"))) const volatile Address bool_stream_fields[7][2][2]{};
EXPORT __attribute__((section(".rdata"))) const volatile Address bool_punct_lookup{};
EXPORT __attribute__((section(".rdata"))) const volatile Address bool_with_name{};
namespace {
struct BoolOutput {
    alignas(void*) unsigned char name[40];
    const void* self;
    unsigned char* ios;
    void* result;
    NumDest80 dest;
    unsigned ver,row,kind,fill;
};
template<class It,class Unit> static void write_bool(BoolOutput& f,It dest,const Unit* text,Size count){
    const x64arm::msvcp_ios::Layout layout{sizeof(void*),f.ver};
    auto at=f.ios+layout.width();
    const auto width=layout.count_bytes()==4?*reinterpret_cast<int*>(at):*reinterpret_cast<long long*>(at);
    const Size padding=width>0 && static_cast<Size>(width)>count?static_cast<Size>(width)-count:0;
    const bool left=(*reinterpret_cast<unsigned*>(f.ios+layout.flags())&0x1c0)==0x40;
    const auto* routines=bool_stream_fields[f.row][f.kind!=0];
    auto repeat=[&](Size n){
        if(f.ver<=70){
            using Fn=It* (__cdecl *)(It*,It,Unit,Size);
            reinterpret_cast<Fn>(routines[1])(&dest,dest,static_cast<Unit>(f.fill),n);
        }else{
            using Fn=It* (__cdecl *)(const void*,It*,It,Unit,Size);
            reinterpret_cast<Fn>(routines[1])(f.self,&dest,dest,static_cast<Unit>(f.fill),n);
        }
    };
    if(!left)repeat(padding);
    if(f.ver<=70){
        using Fn=It* (__cdecl *)(It*,It,const Unit*,Size);
        reinterpret_cast<Fn>(routines[0])(&dest,dest,text,count);
    }else{
        using Fn=It* (__cdecl *)(const void*,It*,It,const Unit*,Size);
        reinterpret_cast<Fn>(routines[0])(f.self,&dest,dest,text,count);
    }
    if(layout.count_bytes()==4)*reinterpret_cast<int*>(at)=0;
    else *reinterpret_cast<long long*>(at)=0;
    if(left)repeat(padding);
    *static_cast<It*>(f.result)=dest;
}
template<class Unit> static void write_bool_name(BoolOutput& f,const Unit* text,Size n){
    if(f.ver==80)write_bool(f,f.dest,text,n);
    else write_bool(f,NumDest{f.dest.failed,f.dest.stream},text,n);
}
template<unsigned Ver,unsigned Kind,class It,class Unit>
static It* bool_output(const void* self,It* out,It dest,unsigned char* ios,Unit fill,bool value){
    constexpr x64arm::msvcp_ios::Layout layout{sizeof(void*),Ver};
    void* punct=nullptr;
    using Lookup=void* (__cdecl *)(unsigned,unsigned,unsigned char*);
    if constexpr(Ver==60)punct=reinterpret_cast<Lookup>(bool_punct_lookup)(Ver,Kind,ios);
    const bool alpha=(*reinterpret_cast<unsigned*>(ios+layout.flags())&0x4000)!=0;
    if constexpr(Ver!=60){
        if(!alpha){
            using Method=It* (MEMBER *)(const void*,It*,It,void*,Unit,long);
            const auto vt=*reinterpret_cast<const Address* const*>(self);
            return reinterpret_cast<Method>(vt[Ver>=110?9:7])(self,out,dest,ios,fill,value?1L:0L);
        }
        punct=reinterpret_cast<Lookup>(bool_punct_lookup)(Ver,Kind,ios);
    }
    BoolOutput f;
    f.self=self;f.ios=ios;f.result=out;f.ver=Ver;f.row=Profile<Ver>::index;f.kind=Kind;f.fill=fill;
    if constexpr(Ver==80)f.dest=dest;
    else f.dest={nullptr,dest.failed,dest.stream};
    if(!alpha){
        const Unit digit=value?'1':'0';
        write_bool_name(f,&digit,1);
    }else if(punct){
        using WithName=int (__cdecl *)(unsigned,unsigned,void*,BoolOutput*,bool);
        reinterpret_cast<WithName>(bool_with_name)(Ver,Kind,punct,&f,value);
    }else{
        constexpr Unit yes[]{'t','r','u','e'},no[]{'f','a','l','s','e'};
        write_bool_name(f,value?yes:no,value?4:5);
    }
    return out;
}
}
EXPORT int __cdecl np_bool_name(BoolOutput* f,const void* text,Size count){
    if(f->kind)write_bool_name(*f,static_cast<const Wide*>(text),count);
    else write_bool_name(*f,static_cast<const unsigned char*>(text),count);
    return 0;
}
#define BOOL_MEMBER(v,k,I,U) \
    EXPORT I* MEMBER npbase##v##_##k##_8(const void* self,I* out,I dest,unsigned char* ios,U fill,bool value){ \
        return bool_output<v,k>(self,out,dest,ios,fill,value); }
#define BOOL_SET(v,I) BOOL_MEMBER(v,0,I,unsigned char) BOOL_MEMBER(v,1,I,Wide) BOOL_MEMBER(v,2,I,Wide)
BOOL_MEMBER(60,0,NumDest,unsigned char) BOOL_MEMBER(60,1,NumDest,Wide)
#ifdef __i386__
BOOL_SET(70,NumDest) BOOL_SET(71,NumDest)
#endif
BOOL_SET(80,NumDest80) BOOL_SET(90,NumDest) BOOL_SET(100,NumDest) BOOL_SET(110,NumDest)
