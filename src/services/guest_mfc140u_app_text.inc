// 只在 ANSI 應用程式 ABI 與內部 UTF-16 服務交界轉換，Unicode 直接借用來源。
static const MfcAppChar *mfc_app_text_from_wide(MfcString *converted, LPCWSTR source) {
#ifdef MFC_ANSI_APP
    return source ? MfcStringInitOtherA(converted, source)->characters : NULL;
#else
    (void)converted;
    return source;
#endif
}

static LPCWSTR mfc_app_text_to_wide(MfcString *converted, const MfcAppChar *source) {
#ifdef MFC_ANSI_APP
    return source ? MfcStringInitOtherW(converted, source)->characters : NULL;
#else
    (void)converted;
    return source;
#endif
}

static void mfc_app_text_release(MfcString *converted) {
    if (converted->characters)
        MfcStringDestroy(converted);
}
