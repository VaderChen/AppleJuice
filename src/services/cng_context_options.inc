/* 匯出名稱、參數數量、設定作業、是否指定內容中的函式。 */
CNG_OPTION(BCryptCreateContext,3,Create,false)
CNG_OPTION(BCryptDeleteContext,2,Delete,false)
CNG_OPTION(BCryptConfigureContext,3,Configure,false)
CNG_OPTION(BCryptQueryContextConfiguration,4,Query,false)
CNG_OPTION(BCryptConfigureContextFunction,5,Configure,true)
CNG_OPTION(BCryptQueryContextFunctionConfiguration,6,Query,true)
CNG_OPTION(BCryptSetContextFunctionProperty,7,SetProperty,true)
CNG_OPTION(BCryptQueryContextFunctionProperty,7,QueryProperty,true)
