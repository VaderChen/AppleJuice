#include "msvcp_ios_transfer.hpp"
using x64arm::msvcp_ios::Transfer;
template<Transfer op,unsigned bytes>
static Size transfer_ios(Size self,Size other){
    x64arm::msvcp_ios::transfer(DirectIosFormat{},self,other,{sizeof(Size),100},op,bytes);
    return self;
}
EXPORT Size MEMBER guest_ios_swap_base(Size s,Size other){return transfer_ios<Transfer::BaseSwap,1>(s,other);}
#define IOS_TRANSFERS(suffix,width) \
    EXPORT Size MEMBER guest_ios_swap_##suffix(Size s,Size r){return transfer_ios<Transfer::IosSwap,width>(s,r);} \
    EXPORT Size MEMBER guest_ios_move_##suffix(Size s,Size r){return transfer_ios<Transfer::IosMove,width>(s,r);} \
    EXPORT Size MEMBER guest_ios_swap_stream_##suffix(Size s,Size r){return transfer_ios<Transfer::StreamSwap,width>(s,r);} \
    EXPORT Size MEMBER guest_ios_swap_input_##suffix(Size s,Size r){return transfer_ios<Transfer::InputSwap,width>(s,r);}
IOS_TRANSFERS(8,1)
IOS_TRANSFERS(16,2)
#undef IOS_TRANSFERS

#include "msvcp_ios_copyfmt.hpp"
extern "C" __declspec(dllimport) void __cdecl CopyIosFormat(Size target,Size source,unsigned version);
using x64arm::msvcp_ios::CopyFormat;
static __attribute__((noinline)) Size copy_ios_format(Size target,Size source,unsigned version,CopyFormat op,unsigned width){
    if(target==source)return target;
    const DirectIosFormat mem{};
    const x64arm::msvcp_ios::Layout layout{sizeof(Size),version};
    before_copyfmt(mem,target,source,layout,op,width);
    if(direct_copyfmt(mem,target,source,layout)){
        copy_format_fields(mem,target,source,layout);
        const auto mask=static_cast<unsigned>(mem.count(source+layout.state()+4));
        const auto result=change_state(mem,target,layout,Change::Exceptions,mask);
        if(result.exception)RaiseIosFailure(version,result.exception,0);
    }else CopyIosFormat(target,source,version);
    after_copyfmt(mem,target,source,layout,op,width);
    return target;
}
#define IOS_COPY(ver,name,op,width) \
    EXPORT Size MEMBER ios_copy##ver##_##name(Size s,Size r){return copy_ios_format(s,r,ver,CopyFormat::op,width);}
#define IOS_FORMATS(ver) IOS_COPY(ver,base,Base,1) IOS_COPY(ver,byte,Typed,1) IOS_COPY(ver,wide,Typed,2)
#define IOS_OLD_FORMATS(ver) IOS_FORMATS(ver) IOS_COPY(ver,assign,AssignBase,1)
IOS_OLD_FORMATS(60)
IOS_COPY(60,assign_byte,AssignTyped,1)
IOS_COPY(60,assign_wide,AssignTyped,2)
#ifdef __i386__
IOS_OLD_FORMATS(70)
IOS_OLD_FORMATS(71)
#endif
IOS_OLD_FORMATS(80)
IOS_OLD_FORMATS(90)
IOS_OLD_FORMATS(100)
IOS_FORMATS(110)
IOS_FORMATS(120)
IOS_FORMATS(140)
#undef IOS_OLD_FORMATS
#undef IOS_FORMATS
#undef IOS_COPY
