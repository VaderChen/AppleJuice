// 登錄名稱與實作分開，以符合各版物件表及參數驗證順序。
#ifdef ATL_CLASS_DLL
ATL_CLASS_DLL("atl.dll", AtlModule, AtlLegacy, AtlLegacy)
ATL_CLASS_DLL("atl80.dll", AtlComModule, Atl80, AtlInline)
ATL_CLASS_DLL("atl90.dll", AtlComModule, AtlInline, AtlInline)
ATL_CLASS_DLL("atl100.dll", AtlComModule, AtlInline, AtlInline)
ATL_CLASS_DLL("atl110.dll", AtlComModule, AtlSplit, AtlSplit)
#endif
#ifdef ATL_CLASS_GET
ATL_CLASS_GET(AtlLegacyGetClassObject, 0)
ATL_CLASS_GET(Atl80GetClassObject, 1)
ATL_CLASS_GET(AtlInlineGetClassObject, 2)
ATL_CLASS_GET(AtlSplitGetClassObject, 3)
#endif
#ifdef ATL_CLASS_REG
ATL_CLASS_REG(AtlLegacy)
ATL_CLASS_REG(AtlInline)
ATL_CLASS_REG(AtlSplit)
#endif
