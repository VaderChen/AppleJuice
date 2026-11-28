// 普通解構入口收到靜態調整後的 this。完整解構入口收到起始位址，
// 刪除入口則從實際的 virtual basic_ios 指標進入。
#include "msvcp_basic_ios.hpp"
#include "msvcp_ios_words.hpp"
#include "msvcp_iostream_layout.hpp"
#define EXPORT extern "C" __declspec(dllexport)
#ifdef __i386__
#define MEMBER __attribute__((thiscall))
#else
#define MEMBER
#endif
using Address=__UINTPTR_TYPE__;
using namespace x64arm;
using Owner=msvcp_iostream::Owner;
namespace {
struct Memory {
    static Address pointer(Address a){return *reinterpret_cast<const Address*>(a);}
    static int count(Address a){return *reinterpret_cast<const int*>(a);}
    static void put_pointer(Address a,Address n){*reinterpret_cast<Address*>(a)=n;}
    static void put_count(Address a,unsigned n){*reinterpret_cast<unsigned*>(a)=n;}
};
}
namespace io=x64arm::msvcp_iostream;
struct StreamServices {
    Address fields[static_cast<unsigned>(io::Slot::Count)];
    Address get(io::Slot slot)const volatile{return fields[static_cast<unsigned>(slot)];}
};
EXPORT __attribute__((section(".rdata"))) const volatile StreamServices io_services[io::class_count]{};
EXPORT __attribute__((section(".rdata"))) const volatile Address io_free{};
namespace {
using BaseDestructor=void (MEMBER *)(Address);
__attribute__((noinline)) void prepare_stream(Address root,unsigned index,unsigned expected,bool displacement){
    const auto delta=Memory::count(Memory::pointer(root)+4);
    const Address ios=root+static_cast<Address>(delta);
    Memory::put_pointer(ios,io_services[index].get(io::Slot::Table));
    if(displacement)Memory::put_count(ios-4,static_cast<unsigned>(delta)-expected);
}
template<unsigned version,unsigned row,Owner owner,unsigned kind> struct StreamDestruction {
    static constexpr unsigned p=sizeof(Address),index=io::class_index(row,owner,kind);
    static constexpr unsigned distance=io::ios_offset(owner,version,p);
    static constexpr unsigned stride=distance+msvcp_basic_ios::stride({p,version});
    static void base(Address root){
        // iostream 的兩個非虛擬基底依建構反序離開，最後的動態型別為 istream。
        constexpr auto last=owner==Owner::Both?Owner::Input:owner;
        prepare_stream(root,io::class_index(row,last,kind),io::ios_offset(last,version,p),version>=110);
    }
    static void destroy_ios(Address ios){reinterpret_cast<BaseDestructor>(io_services[index].get(io::Slot::Destroy))(ios);}
    static void complete(Address root){
        base(root);
        destroy_ios(root+static_cast<Address>(Memory::count(Memory::pointer(root)+4)));
    }
    static Address vector(Address ios,unsigned flags){
        const auto adjustment=version>=110?Memory::count(ios-4):0;
        const auto root=ios-static_cast<Address>(adjustment)-distance;
        Address allocation=root;
        if(flags&2U){
            allocation-=p;
            auto remaining=Memory::pointer(allocation);
            while(remaining)destroy_ios(root+(--remaining)*stride+distance);
        }else destroy_ios(ios);
        if(flags&3U)reinterpret_cast<void (__cdecl *)(Address)>(io_free)(allocation);
        return root;
    }
};
}
#define IO_CLASS(v,r,o,i,k) \
    EXPORT void MEMBER iob##v##_##i##_##k(Address self){using T=StreamDestruction<v,r,Owner::o,k>;T::base(self-T::distance);} \
    EXPORT void MEMBER ioc##v##_##i##_##k(Address self){StreamDestruction<v,r,Owner::o,k>::complete(self);} \
    EXPORT Address MEMBER iov##v##_##i##_##k(Address self,unsigned flags){return StreamDestruction<v,r,Owner::o,k>::vector(self,flags);}
#define IO_UNIT(v,r,k) IO_CLASS(v,r,Output,1,k) IO_CLASS(v,r,Input,2,k) IO_CLASS(v,r,Both,3,k)
#define IO_PROFILE(v,r) IO_UNIT(v,r,0) IO_UNIT(v,r,1) IO_UNIT(v,r,2)
IO_UNIT(60,0,0) IO_UNIT(60,0,1)
#ifdef __i386__
IO_PROFILE(70,1) IO_PROFILE(71,2)
#endif
IO_PROFILE(80,3) IO_PROFILE(90,4) IO_PROFILE(100,5) IO_PROFILE(110,6) IO_PROFILE(120,7) IO_PROFILE(140,8)
#undef IO_PROFILE
#undef IO_UNIT
#undef IO_CLASS

EXPORT __attribute__((section(".rdata"))) const volatile Address io_initialize{},io_copy_lists{};
namespace {
using C=io::Slot;
using Unary=Address (MEMBER *)(Address);
using Binary=Address (MEMBER *)(Address,Address);
Address virtual_ios(Address stream){return stream+static_cast<Address>(Memory::count(Memory::pointer(stream)+4));}
enum class Construction {Buffer,Bare,Copy,Move};
struct ConstructionLayout {unsigned version,index,width,offset,second;Owner owner;};
__attribute__((noinline)) Address construct_stream(Address root,Address source,unsigned standard,unsigned owns,
        Construction operation,bool initialize,const ConstructionLayout& l){
    const auto& methods=io_services[l.index];
    if(owns){
        Memory::put_pointer(root,methods.get(C::Primary));
        if(l.owner==Owner::Both)Memory::put_pointer(root+l.second,methods.get(C::Secondary));
    }
    const Address ios=virtual_ios(root);
    const bool copy=operation==Construction::Copy,move=operation==Construction::Move;
    const Address src_ios=copy || move?virtual_ios(source):0;
    if(owns){
        if(copy){
            constexpr msvcp_ios::Layout vc6{sizeof(Address),60};
            if(Memory::pointer(src_ios+msvcp_ios::word_head(vc6)) || Memory::pointer(src_ios+msvcp_ios::event_head(vc6))){
                using Copy=void (__cdecl *)(Address,Address,unsigned);
                reinterpret_cast<Copy>(io_copy_lists)(ios,src_ios,l.width);
            }else reinterpret_cast<Binary>(methods.get(C::Copy))(ios,src_ios);
        }
        else reinterpret_cast<Unary>(methods.get(C::Default))(ios);
    }
    const bool input_base=l.owner==Owner::Both && operation==Construction::Buffer;
    const auto install=[&](unsigned index,unsigned offset){
        Memory::put_pointer(ios,io_services[index].get(C::Table));
        if(l.version>=110)Memory::put_count(ios-4,static_cast<unsigned>(ios-root)-offset);
    };
    // basic_iostream 的建構順序可由 widen 的客體 facet 觀察。
    if(input_base)install(l.index-3,io::ios_offset(Owner::Input,l.version,sizeof(Address)));
    else install(l.index,l.offset);
    if(l.owner!=Owner::Output && operation!=Construction::Bare){
        if(l.version<100)Memory::put_pointer(root+sizeof(Address),copy?Memory::pointer(source+sizeof(Address)):0);
        else *reinterpret_cast<unsigned long long*>(root+8)=move && l.owner==Owner::Input?*reinterpret_cast<const unsigned long long*>(source+8):0;
    }
    if(operation==Construction::Bare && standard){
        if(l.version>=80)reinterpret_cast<void (__cdecl *)(Address)>(methods.get(C::Add))(ios);
        else reinterpret_cast<void (MEMBER *)(Address)>(methods.get(C::Add))(ios);
    }
    if(initialize){
        // init 會配置 locale、呼叫使用者 facet。宿主續行持有虛擬基底的解構責任。
        using Initialize=void (__cdecl *)(Address,Address,unsigned,unsigned);
        reinterpret_cast<Initialize>(io_initialize)(ios,move?0:source,l.index,(standard?1U:0U)|(owns?2U:0U));
        if(move){
            reinterpret_cast<void (MEMBER *)(Address,Address)>(methods.get(C::Move))(ios,src_ios);
            if(l.owner==Owner::Input)*reinterpret_cast<unsigned long long*>(source+8)=0;
        }
    }
    if(input_base)install(l.index,l.offset);
    return root;
}
template<unsigned ver,unsigned row,Owner owner,unsigned k> struct ConstructionType {
    static constexpr ConstructionLayout layout{ver,io::class_index(row,owner,k),k?2U:1U,
        io::ios_offset(owner,ver,sizeof(Address)),io::input_size(ver,sizeof(Address)),owner};
};
template<Owner owner,unsigned k> Address assign_stream(Address root,Address rhs){
    if(root!=rhs){
        const auto member=io_services[io::class_index(0,owner,k)].get(C::Assign);
        reinterpret_cast<Binary>(member)(virtual_ios(root),virtual_ios(rhs));
        if constexpr(owner!=Owner::Output)Memory::put_pointer(root+sizeof(Address),Memory::pointer(rhs+sizeof(Address)));
    }
    return root;
}
}
#define CT(v,r,o,k) ConstructionType<v,r,Owner::o,k>::layout
#define INPUT(v,r,k) \
    EXPORT Address MEMBER buffer##v##_2_##k(Address s,Address b,bool standard,int own){return construct_stream(s,b,standard,own,Construction::Buffer,true,CT(v,r,Input,k));} \
    EXPORT Address MEMBER conditional##v##_2_##k(Address s,Address b,bool standard,bool skip,int own){return construct_stream(s,b,standard,own,Construction::Buffer,!skip,CT(v,r,Input,k));} \
    EXPORT Address MEMBER bare##v##_2_##k(Address s,int,int own){return construct_stream(s,0,1,own,Construction::Bare,false,CT(v,r,Input,k));}
#define OUTPUT(v,r,k) \
    EXPORT Address MEMBER buffer##v##_1_##k(Address s,Address b,bool standard,int own){return construct_stream(s,b,standard,own,Construction::Buffer,true,CT(v,r,Output,k));} \
    EXPORT Address MEMBER standard##v##_1_##k(Address s,int,bool standard,int own){return construct_stream(s,0,standard,own,Construction::Bare,false,CT(v,r,Output,k));}
#define OLD_OUTPUT(v,r,k) \
    EXPORT Address MEMBER bare##v##_1_##k(Address s,int,int own){return construct_stream(s,0,1,own,Construction::Bare,false,CT(v,r,Output,k));}
#define BOTH(v,r,k) \
    EXPORT Address MEMBER buffer##v##_3_##k(Address s,Address b,int own){return construct_stream(s,b,0,own,Construction::Buffer,true,CT(v,r,Both,k));}
#define COPY(o,i,k) \
    EXPORT Address MEMBER copy60_##i##_##k(Address s,Address rhs,int own){return construct_stream(s,rhs,0,own,Construction::Copy,false,CT(60,0,o,k));} \
    EXPORT Address MEMBER assign60_##i##_##k(Address s,Address rhs){return assign_stream<Owner::o,k>(s,rhs);}
#define MOVE(v,r,o,i,k) \
    EXPORT Address MEMBER move##v##_##i##_##k(Address s,Address rhs,int own){return construct_stream(s,rhs,0,own,Construction::Move,true,CT(v,r,o,k));}
#define GENERATE(v,r,k) INPUT(v,r,k) OUTPUT(v,r,k) BOTH(v,r,k)
#define UNITS(f,v,r) f(v,r,0) f(v,r,1) f(v,r,2)
#define VC6(k) INPUT(60,0,k) BOTH(60,0,k) OLD_OUTPUT(60,0,k) COPY(Input,2,k) COPY(Output,1,k) COPY(Both,3,k) \
    EXPORT Address MEMBER conditional60_1_##k(Address s,Address b,bool standard,bool init,int own){return construct_stream(s,b,standard,own,Construction::Buffer,init,CT(60,0,Output,k));}
#define MODERN(v,r,k) GENERATE(v,r,k) MOVE(v,r,Input,2,k) MOVE(v,r,Output,1,k) MOVE(v,r,Both,3,k)
VC6(0) VC6(1)
#ifdef __i386__
UNITS(GENERATE,70,1) UNITS(OLD_OUTPUT,70,1) UNITS(GENERATE,71,2) UNITS(OLD_OUTPUT,71,2)
#endif
UNITS(GENERATE,80,3) UNITS(OLD_OUTPUT,80,3) UNITS(GENERATE,90,4)
UNITS(MODERN,100,5) UNITS(MODERN,110,6) UNITS(MODERN,120,7) UNITS(MODERN,140,8)

using Manipulator=Address (__cdecl *)(Address);
EXPORT Address MEMBER apply_stream(Address stream,Manipulator callback){
    return callback(stream);
}
EXPORT Address MEMBER apply_ios(Address stream,Manipulator callback){
    callback(virtual_ios(stream));
    return stream;
}

#include "guest_msvcp_num_input.inc"
#include "guest_msvcp_float_field_abi.inc"

// 每個 CRT／字元特化各有自己的計數；客體與宿主回退共用同一格。
EXPORT __attribute__((section(".rdata"))) const volatile Address standard_init_cells[7][3]={};
template<unsigned slot,unsigned kind> static void construct_standard(){
    auto& count=*reinterpret_cast<unsigned*>(standard_init_cells[slot][kind]);
    count=static_cast<int>(count)<0?1U:count+1;
}
#define STD_CONSTRUCT(ver,slot,kind) \
    EXPORT Address MEMBER standard_init##ver##_##kind(Address self){construct_standard<slot,kind>();return self;}
#define STD_CONSTRUCT_ALL(ver,slot) STD_CONSTRUCT(ver,slot,0) STD_CONSTRUCT(ver,slot,1) STD_CONSTRUCT(ver,slot,2)
#define STD_STATIC(ver,slot) \
    EXPORT Address __cdecl standard_init##ver##_count(){return standard_init_cells[slot][0];} \
    EXPORT void __cdecl standard_init##ver##_ctor(Address){construct_standard<slot,0>();}
STD_CONSTRUCT(60,0,0)
STD_CONSTRUCT(60,0,2)
#ifdef __i386__
STD_CONSTRUCT_ALL(70,1)
STD_CONSTRUCT_ALL(71,2)
#endif
STD_CONSTRUCT_ALL(80,3) STD_STATIC(80,3)
STD_CONSTRUCT_ALL(90,4) STD_STATIC(90,4)
STD_CONSTRUCT_ALL(100,5) STD_STATIC(100,5)
STD_CONSTRUCT_ALL(110,6) STD_STATIC(110,6)
#undef STD_CONSTRUCT
#undef STD_CONSTRUCT_ALL
#undef STD_STATIC
EXPORT Address MEMBER standard_init_assign(Address self,Address){return self;}
