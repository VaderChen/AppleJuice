// _Mpunct 用呼叫端的國際旗標；moneypunct 的布林模板參數決定同一個欄位。
#define MP_BASE(T,K) \
    NL_METHOD("??0",T,"QAE@I_N@Z","QEAA@_K_N@Z",PunctRefs,60,90,K), \
    NL_METHOD("??0",T,"QAE@ABV_Locinfo@1@I_N@Z","QEAA@AEBV_Locinfo@1@_K_N@Z",PunctInfo,60,80,K), \
    NL_METHOD("??0",T,"QAE@ABV_Locinfo@1@I_N1@Z","QEAA@AEBV_Locinfo@1@_K_N2@Z",PunctInfo,90,90,K), \
    NL_METHOD("??0",T,"IAE@PBDI_N@Z","IEAA@PEBD_K_N@Z",PunctNamed,80,80,K), \
    NL_METHOD("??0",T,"IAE@PBDI_N1@Z","IEAA@PEBD_K_N2@Z",PunctNamed,90,90,K), \
    NL_METHOD("??1",T,"UAE@XZ","UEAA@XZ",PunctDestroy,60,60,K), \
    NL_METHOD("??1",T,"MAE@XZ","MEAA@XZ",PunctDestroy,70,90,K), \
    NL_METHOD("?_Getcat@",T,"SAIXZ","SA_KXZ",PunctCategory,60,60,K)
#define MP_DERIVED(T,K) \
    NL_METHOD("??0",T,"QAE@I@Z","QEAA@_K@Z",PunctRefs,60,90,K), \
    NL_METHOD("??0",T,"QAE@ABV_Locinfo@1@I@Z","QEAA@AEBV_Locinfo@1@_K@Z",PunctInfo,60,80,K), \
    NL_METHOD("??0",T,"QAE@ABV_Locinfo@1@I_N@Z","QEAA@AEBV_Locinfo@1@_K_N@Z",PunctInfo,90,90,K), \
    NL_METHOD("??0",T,"IAE@PBDI@Z","IEAA@PEBD_K@Z",PunctNamed,80,90,K), \
    NL_METHOD("??_F",T,"QAEXXZ","QEAAXXZ",PunctClosure,60,90,K), \
    NL_METHOD("??1",T,"UAE@XZ","UEAA@XZ",PunctDestroy,60,71,K), \
    NL_METHOD("??1",T,"MAE@XZ","MEAA@XZ",PunctDestroy,80,90,K), \
    NL_METHOD("?_Getcat@",T,"SAIXZ","SA_KXZ",PunctCategory,60,60,K), \
    NL_METHOD("?_Getcat@",T,"SAIPAPBVfacet@locale@2@@Z","SA_KPEAPEBVfacet@locale@2@@Z",PunctCategory,70,80,K), \
    NL_METHOD("?_Getcat@",T,"SAIPAPBVfacet@locale@2@PBV42@@Z","SA_KPEAPEBVfacet@locale@2@PEBV42@@Z",PunctCategory,90,90,K)
#define MP_ENTRIES(T,K) MP_BASE("?$_Mpunct@" T "@std@@",2*K), \
    MP_DERIVED("?$moneypunct@" T "$0A@@std@@",2*K),MP_DERIVED("?$moneypunct@" T "$00@std@@",2*K+1)
MP_ENTRIES("D",0),MP_ENTRIES("G",1),MP_ENTRIES("_W",2),
#undef MP_ENTRIES
#undef MP_DERIVED
#undef MP_BASE
