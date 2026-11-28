// 不同版本有三種參數配置；各入口尾端呼叫同一份常駐欄位解析器。
EXPORT __attribute__((section(".rdata"))) const volatile Address float_input_target{};
using FloatFieldRoutine=int (__cdecl *)(unsigned,unsigned,const void*,char*,void*,void*,void*,int*,bool);
#define FF_ARGS char* out,void* begin,void* end,void* loc
#define FF_STATIC(V,K) EXPORT int __cdecl ff##V##_##K(FF_ARGS){return reinterpret_cast<FloatFieldRoutine>(float_input_target)(V,K,nullptr,out,begin,end,loc,nullptr,false);}
#define FF_OLD(V,K) EXPORT int __cdecl ff##V##_##K(const void* self,FF_ARGS){return reinterpret_cast<FloatFieldRoutine>(float_input_target)(V,K,self,out,begin,end,loc,nullptr,false);}
#define FF_NEW(V,K) EXPORT int __cdecl ff##V##_##K(const void* self,FF_ARGS,int* scale){return reinterpret_cast<FloatFieldRoutine>(float_input_target)(V,K,self,out,begin,end,loc,scale,false);}
#define FF_HEX(V,K) EXPORT int __cdecl fx##V##_##K(const void* self,FF_ARGS,int* scale){return reinterpret_cast<FloatFieldRoutine>(float_input_target)(V,K,self,out,begin,end,loc,scale,true);}
#define FF_KINDS(M,V) M(V,0) M(V,1) M(V,2)
FF_STATIC(60,0) FF_STATIC(60,1)
#ifdef __i386__
FF_KINDS(FF_STATIC,70) FF_KINDS(FF_OLD,71)
#endif
FF_KINDS(FF_OLD,80) FF_KINDS(FF_OLD,90) FF_KINDS(FF_HEX,90)
#define FF_BOTH(V) FF_KINDS(FF_NEW,V) FF_KINDS(FF_HEX,V)
FF_BOTH(100) FF_BOTH(110) FF_BOTH(120) FF_BOTH(140)
#undef FF_BOTH
#undef FF_KINDS
#undef FF_HEX
#undef FF_NEW
#undef FF_OLD
#undef FF_STATIC
#undef FF_ARGS
