#include "msvcp_ios_state.hpp"
extern "C" __declspec(dllimport) void __cdecl RaiseIosFailure(unsigned version,unsigned bits,unsigned rethrow);
using x64arm::msvcp_ios::Change;

template<unsigned version,Change op>
static Size ios_change(Size self,Size argument,bool rethrow=false){
    const auto result=x64arm::msvcp_ios::change_state(DirectStreamMemory{},self,{sizeof(Size),version},op,argument);
    if(result.exception)RaiseIosFailure(version,result.exception,rethrow);
    return result.previous;
}
#define IOS_RETHROW(ver,prefix) \
    EXPORT void MEMBER prefix##base_clear_rethrow(Size s,unsigned v,bool r){ios_change<ver,Change::ClearBase>(s,v,r);} \
    EXPORT void MEMBER prefix##base_set_rethrow(Size s,unsigned v,bool r){ios_change<ver,Change::SetBase>(s,v,r);} \
    EXPORT void MEMBER prefix##stream_clear_rethrow(Size s,unsigned v,bool r){ios_change<ver,Change::ClearStream>(s,v,r);} \
    EXPORT void MEMBER prefix##stream_set_rethrow(Size s,unsigned v,bool r){ios_change<ver,Change::SetStream>(s,v,r);}
#define IOS_CHANGE(ver,prefix,State) \
    IOS_RETHROW(ver,prefix) \
    EXPORT void MEMBER prefix##base_clear(Size s,State v){ios_change<ver,Change::ClearBase>(s,v);} \
    EXPORT void MEMBER prefix##base_set(Size s,State v){ios_change<ver,Change::SetBase>(s,v);} \
    EXPORT void MEMBER prefix##stream_clear(Size s,State v){ios_change<ver,Change::ClearStream>(s,v);} \
    EXPORT void MEMBER prefix##stream_set(Size s,State v){ios_change<ver,Change::SetStream>(s,v);} \
    EXPORT void MEMBER prefix##exceptions(Size s,unsigned v){ios_change<ver,Change::Exceptions>(s,v);} \
    EXPORT Size MEMBER prefix##buffer(Size s,Size v){return ios_change<ver,Change::Buffer>(s,v);}
IOS_CHANGE(60,guest_iostate60_,unsigned short)
#ifdef __i386__
IOS_CHANGE(70,guest_iostate70_,unsigned)
IOS_CHANGE(71,guest_iostate71_,unsigned)
#endif
IOS_RETHROW(80,guest_iostate80_)
IOS_CHANGE(90,guest_iostate90_,unsigned)
IOS_CHANGE(100,guest_iostate100_,unsigned)
IOS_RETHROW(110,guest_iostate110_)
IOS_CHANGE(120,guest_iostate120_,unsigned)
IOS_RETHROW(140,guest_iostate140_)
#undef IOS_CHANGE
#undef IOS_RETHROW
