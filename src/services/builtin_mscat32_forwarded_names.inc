// 簽署目錄透過 WinTrust 使用同一組程序控制代碼、成員與目錄資料庫。
inline constexpr ForwardedExportName mscat32_names[]{
    {"CryptCATAdminAcquireContext",3},
    {"CryptCATAdminAddCatalog",3},
    {"CryptCATAdminCalcHashFromFileHandle",3},
    {"CryptCATAdminEnumCatalogFromHash",3},
    {"CryptCATAdminReleaseCatalogContext",3},
    {"CryptCATAdminReleaseContext",3},
    {"CryptCATCatalogInfoFromContext",3},
    {"CryptCATClose",3},
    {"CryptCATEnumerateAttr",3},
    {"CryptCATEnumerateCatAttr",3},
    {"CryptCATEnumerateMember",3},
    {"CryptCATGetAttrInfo",3},
    {"CryptCATGetCatAttrInfo",3},
    {"CryptCATGetMemberInfo",3},
    {"CryptCATOpen",3},
    {"CryptCATPersistStore",3},
    {"CryptCATPutAttrInfo",3},
    {"CryptCATPutCatAttrInfo",3},
    {"CryptCATPutMemberInfo",3},
    {"IsCatalogFile",3},
};
inline constexpr ForwardedExports mscat32_forwarders[]{
    {"mscat32.dll","wintrust.dll",mscat32_names}
};
