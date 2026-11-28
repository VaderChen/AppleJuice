#define MG_ITER(T) "?AV?$istreambuf_iterator@" T "U?$char_traits@" T "@std@@@2@V32@"
#define MG_STRING(T) "V?$basic_string@" T "U?$char_traits@" T "@std@@V?$allocator@" T "@2@@2@"
#define MG_INPUT(T,C,K) \
    NL_METHOD("?_Getmfld@",C,"ABE?A" MG_STRING(T) "AAV?$istreambuf_iterator@" T "U?$char_traits@" T "@std@@@2@0_NAAVios_base@2@@Z","AEBA?A" MG_STRING(T) "AEAV?$istreambuf_iterator@" T "U?$char_traits@" T "@std@@@2@0_NAEAVios_base@2@@Z",GetField,60,90,2*K), \
    NL_METHOD("?do_get@",C,"MBE" MG_ITER(T) "0_NAAVios_base@2@AAHAA" MG_STRING(T) "@Z","MEBA" MG_ITER(T) "0_NAEAVios_base@2@AEAHAEA" MG_STRING(T) "@Z",GetString,60,90,2*K), \
    NL_METHOD("?do_get@",C,"MBE" MG_ITER(T) "0_NAAVios_base@2@AAHAAO@Z","MEBA" MG_ITER(T) "0_NAEAVios_base@2@AEAHAEAO@Z",GetAmount,60,90,2*K), \
    NL_METHOD("??0",C,"QAE@I@Z","QEAA@_K@Z",GetRefs,60,90,2*K), \
    NL_METHOD("??0",C,"QAE@ABV_Locinfo@1@I@Z","QEAA@AEBV_Locinfo@1@_K@Z",GetInfo,60,90,2*K), \
    NL_METHOD("??_F",C,"QAEXXZ","QEAAXXZ",GetClosure,60,90,2*K), \
    NL_METHOD("??1",C,"UAE@XZ","UEAA@XZ",Destroy,60,60,2*K), \
    NL_METHOD("??1",C,"MAE@XZ","MEAA@XZ",Destroy,70,90,2*K), \
    NL_METHOD("?_Getcat@",C,"SAIXZ","SA_KXZ",GetCategory,60,60,2*K), \
    NL_METHOD("?_Getcat@",C,"SAIPAPBVfacet@locale@2@@Z","SA_KPEAPEBVfacet@locale@2@@Z",GetCategory,70,80,2*K), \
    NL_METHOD("?_Getcat@",C,"SAIPAPBVfacet@locale@2@PBV42@@Z","SA_KPEAPEBVfacet@locale@2@PEBV42@@Z",GetCategory,90,90,2*K)
#define MG_INPUT_TYPE(T,K) MG_INPUT(T,NL_OWNER("money","get","i",T),K)
MG_INPUT_TYPE("D",0),MG_INPUT_TYPE("G",1),MG_INPUT_TYPE("_W",2),
#undef MG_INPUT_TYPE
#undef MG_INPUT
#undef MG_STRING
#undef MG_ITER
