#define MP_ITER(T) "?AV?$ostreambuf_iterator@" T "U?$char_traits@" T "@std@@@2@V32@"
#define MP_STRING(T) "V?$basic_string@" T "U?$char_traits@" T "@std@@V?$allocator@" T "@2@@2@"
#define MP_OUTPUT(T,C,K) \
    NL_METHOD("?_Putmfld@",C,"ABE" MP_ITER(T) "_NAAVios_base@2@" T "1" MP_STRING(T) "@Z","AEBA" MP_ITER(T) "_NAEAVios_base@2@" T "1" MP_STRING(T) "@Z",PutField,60,90,2*K), \
    NL_METHOD("?do_put@",C,"MBE" MP_ITER(T) "_NAAVios_base@2@" T "AB" MP_STRING(T) "@Z","MEBA" MP_ITER(T) "_NAEAVios_base@2@" T "AEB" MP_STRING(T) "@Z",PutString,60,90,2*K), \
    NL_METHOD("?do_put@",C,"MBE" MP_ITER(T) "_NAAVios_base@2@" T "O@Z","MEBA" MP_ITER(T) "_NAEAVios_base@2@" T "O@Z",PutAmount,60,90,2*K), \
    NL_METHOD("??0",C,"QAE@I@Z","QEAA@_K@Z",PutRefs,60,90,2*K), \
    NL_METHOD("??0",C,"QAE@ABV_Locinfo@1@I@Z","QEAA@AEBV_Locinfo@1@_K@Z",PutInfo,60,90,2*K), \
    NL_METHOD("??_F",C,"QAEXXZ","QEAAXXZ",PutClosure,60,90,2*K), \
    NL_METHOD("??1",C,"UAE@XZ","UEAA@XZ",Destroy,60,60,2*K), \
    NL_METHOD("??1",C,"MAE@XZ","MEAA@XZ",Destroy,70,90,2*K), \
    NL_METHOD("?_Getcat@",C,"SAIXZ","SA_KXZ",PutCategory,60,60,2*K), \
    NL_METHOD("?_Getcat@",C,"SAIPAPBVfacet@locale@2@@Z","SA_KPEAPEBVfacet@locale@2@@Z",PutCategory,70,80,2*K), \
    NL_METHOD("?_Getcat@",C,"SAIPAPBVfacet@locale@2@PBV42@@Z","SA_KPEAPEBVfacet@locale@2@PEBV42@@Z",PutCategory,90,90,2*K)
#define MP_OUTPUT_TYPE(T,K) MP_OUTPUT(T,NL_OWNER("money","put","o",T),K)
MP_OUTPUT_TYPE("D",0),MP_OUTPUT_TYPE("G",1),MP_OUTPUT_TYPE("_W",2),
#undef MP_OUTPUT_TYPE
#undef MP_OUTPUT
#undef MP_STRING
#undef MP_ITER
