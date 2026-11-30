// 各 DLL 的登錄函式與序號。舊版的兩參數解除註冊不處理型別庫。
ATL_SERVER("atl.dll",AtlModuleRegisterServer,18,3)
ATL_SERVER("atl.dll",AtlModuleUnregisterServer,22,2)
ATL_SERVER("atl.dll",AtlModuleUnregisterServerEx,57,3)
ATL_SERVER("atl80.dll",AtlComModuleRegisterServer,18,3)
ATL_SERVER("atl80.dll",AtlComModuleUnregisterServer,22,3)
ATL_SERVER("atl90.dll",AtlComModuleUnregisterServer,22,3)
ATL_SERVER("atl100.dll",AtlComModuleUnregisterServer,22,3)
ATL_SERVER("atl110.dll",AtlComModuleUnregisterServer,22,3)
