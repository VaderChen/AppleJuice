// 使用同一份字串表，因此列舉索引與別名查詢皆回傳客體內的穩定位址。
U_CAPI int32_t U_EXPORT2 ucnv_countAvailable() {
    return static_cast<int32_t>(sizeof(available_names)/sizeof(available_names[0]));
}
U_CAPI const char* U_EXPORT2 ucnv_getAvailableName(int32_t index) {
    return index>=0 && index<ucnv_countAvailable()?GET_STRING(available_names[index]):nullptr;
}
