/* 系統設定與執行環境類別：Windows.System.Profile.AnalyticsInfo、Windows.System.UserProfile.GlobalizationPreferences、
   Windows.UI.ViewManagement.AccessibilitySettings、Windows.Media.ClosedCaptioning.ClosedCaptionProperties、
   Windows.ApplicationModel.Package（未封裝程序）與 Windows.System.Threading.ThreadPool。
   資料沿用既有的版本、語系、地理位置、登錄與執行緒池服務。由 guest_winrt_system.c 引入。 */

NTSYSAPI NTSTATUS NTAPI RtlGetVersion(PRTL_OSVERSIONINFOW);
#ifndef CAL_JULIAN
#define CAL_JULIAN 13
#endif
#ifndef CAL_PERSIAN
#define CAL_PERSIAN 22
#endif
#ifndef CAL_UMALQURA
#define CAL_UMALQURA 23
#endif

static const GUID iid_analytics_statics = {0x1d5ee066, 0x188d, 0x5ba9, {0x43, 0x87, 0xac, 0xae, 0xb0, 0xe7, 0xe3, 0x05}};
static const GUID iid_analytics_version = {0x926130b8, 0x9955, 0x4c74, {0xbd, 0xc1, 0x7c, 0xd0, 0xde, 0xcf, 0x9b, 0x03}};
static const GUID iid_globalization = {0x01bf4326, 0xed37, 0x4e96, {0xb0, 0xe9, 0xc1, 0x34, 0x0d, 0x1e, 0xa1, 0x58}};
static const GUID iid_accessibility = {0xfe0e8147, 0xc4c0, 0x4562, {0xb9, 0x62, 0x13, 0x27, 0xb5, 0x2a, 0xd5, 0xb9}};
static const GUID iid_caption_statics = {0x10aa1f84, 0xcc30, 0x4141, {0xb5, 0x03, 0x52, 0x72, 0x28, 0x9e, 0x0c, 0x20}};
static const GUID iid_package_statics = {0x4e534bdf, 0x2960, 0x4878, {0x97, 0xa4, 0x96, 0x24, 0xde, 0xb7, 0x2f, 0x2d}};
static const GUID iid_thread_pool = {0xb6bf67dd, 0x84bd, 0x44f8, {0xac, 0x1c, 0x93, 0xeb, 0xcb, 0x9d, 0xba, 0x91}};
static const GUID iid_async_action = {0x5a648006, 0x843a, 0x4da9, {0x86, 0x5b, 0x9d, 0x26, 0xe5, 0xdf, 0xad, 0x7b}};

/* ---- 事件登錄表：token 全程序遞增，移除未知 token 視為成功（WinRT 慣例） ---- */
typedef struct {
    EventRegistrationToken token;
    IUnknown *handler;
} EventEntry;
typedef struct {
    SRWLOCK lock;
    EventEntry *items;
    UINT32 count, capacity;
} EventList;
static volatile LONG64 event_tokens;
static HRESULT event_add(EventList *list, IUnknown *handler, EventRegistrationToken *token) {
    if (!token)
        return E_POINTER;
    token->value = 0;
    if (!handler)
        return E_INVALIDARG;
    HRESULT hr = S_OK;
    AcquireSRWLockExclusive(&list->lock);
    if (list->count == list->capacity) {
        UINT32 capacity = list->capacity ? list->capacity * 2 : 4;
        EventEntry *items = alloc_zero(capacity * sizeof(EventEntry));
        if (!items)
            hr = E_OUTOFMEMORY;
        else {
            copy_bytes(items, list->items, list->count * sizeof(EventEntry));
            dispose_memory(list->items);
            list->items = items;
            list->capacity = capacity;
        }
    }
    if (SUCCEEDED(hr)) {
        IUnknown_AddRef(handler);
        token->value = InterlockedIncrement64(&event_tokens);
        list->items[list->count++] = (EventEntry){*token, handler};
    }
    ReleaseSRWLockExclusive(&list->lock);
    return hr;
}
static HRESULT event_remove(EventList *list, EventRegistrationToken token) {
    IUnknown *handler = NULL;
    AcquireSRWLockExclusive(&list->lock);
    for (UINT32 i = 0; i < list->count; ++i)
        if (list->items[i].token.value == token.value) {
            handler = list->items[i].handler;
            list->items[i] = list->items[--list->count];
            break;
        }
    ReleaseSRWLockExclusive(&list->lock);
    if (handler)
        IUnknown_Release(handler);
    return S_OK;
}
static void event_clear(EventList *list) {
    for (UINT32 i = 0; i < list->count; ++i)
        IUnknown_Release(list->items[i].handler);
    dispose_memory(list->items);
    list->items = NULL;
    list->count = list->capacity = 0;
}

/* ---- AnalyticsInfo ---- */
static void decimal_text(UINT64 value, WCHAR *text) {
    WCHAR digits[24];
    unsigned n = 0;
    do
        digits[n++] = (WCHAR)(L'0' + value % 10);
    while (value /= 10);
    for (unsigned i = 0; i < n; ++i)
        text[i] = digits[n - 1 - i];
    text[n] = 0;
}
INSPECT_METHODS(IAnalyticsVersionInfo, aver)
static HRESULT STDMETHODCALLTYPE aver_family(IAnalyticsVersionInfo *s, HSTRING *out) {
    (void)s;
    return make_string(L"Windows.Desktop", out);
}
/* DeviceFamilyVersion 是 major.minor.build.revision 各 16 位元合成的 64 位元十進位字串；revision 取 UBR。 */
static HRESULT STDMETHODCALLTYPE aver_version(IAnalyticsVersionInfo *s, HSTRING *out) {
    (void)s;
    RTL_OSVERSIONINFOW info = {0};
    info.dwOSVersionInfoSize = sizeof(info);
    if (RtlGetVersion(&info) < 0)
        return E_FAIL;
    DWORD revision = 0, bytes = sizeof(revision);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"UBR",
                     RRF_RT_REG_DWORD | RRF_SUBKEY_WOW6464KEY, NULL, &revision, &bytes) != ERROR_SUCCESS)
        revision = 0;
    UINT64 packed = (UINT64)(info.dwMajorVersion & 0xffff) << 48 | (UINT64)(info.dwMinorVersion & 0xffff) << 32 |
                    (UINT64)(info.dwBuildNumber & 0xffff) << 16 | (revision & 0xffff);
    WCHAR text[24];
    decimal_text(packed, text);
    return make_string(text, out);
}
static const IAnalyticsVersionInfoVtbl aver_vt = {INSPECT_SLOTS(aver), aver_family, aver_version};
static const Binding analytics_version_bindings[] = {{&iid_analytics_version, &aver_vt}};
INSPECT_METHODS(IAnalyticsInfoStatics, astat)
static HRESULT STDMETHODCALLTYPE astat_version(IAnalyticsInfoStatics *s, IAnalyticsVersionInfo **out) {
    (void)s;
    CHECK_OUT(out);
    *out = NULL;
    Object *o = make_object(sizeof(Object), analytics_version_bindings, 1, L"Windows.System.Profile.AnalyticsVersionInfo", NULL);
    return o ? publish(o, &iid_analytics_version, (void **)out) : E_OUTOFMEMORY;
}
static HRESULT STDMETHODCALLTYPE astat_form(IAnalyticsInfoStatics *s, HSTRING *out) {
    (void)s;
    return make_string(L"Desktop", out);
}
static const IAnalyticsInfoStaticsVtbl astat_vt = {INSPECT_SLOTS(astat), astat_version, astat_form};
static const Binding analytics_factory_bindings[] = {{&iid_activation, &activation_none_vt}, {&iid_analytics_statics, &astat_vt}};

/* ---- GlobalizationPreferences：沿用使用者預設語系、偏好 UI 語言與地理位置 ---- */
static HRESULT string_list(const WCHAR *const *texts, UINT32 count, void **out) {
    void **items = alloc_zero((count ? count : 1) * sizeof(void *));
    if (!items)
        return E_OUTOFMEMORY;
    HRESULT hr = S_OK;
    UINT32 n = 0;
    for (; n < count && SUCCEEDED(hr); ++n)
        hr = make_string(texts[n], (HSTRING *)&items[n]);
    if (FAILED(hr)) {
        for (UINT32 i = 0; i < n; ++i)
            release_item(TRUE, items[i]);
        dispose_memory(items);
        return hr;
    }
    return make_vector(&vt_string, items, count, out);
}
static DWORD locale_number(LCTYPE type, DWORD fallback) {
    DWORD value = 0;
    return GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, type | LOCALE_RETURN_NUMBER, (WCHAR *)&value, sizeof(value) / sizeof(WCHAR))
               ? value
               : fallback;
}
INSPECT_METHODS(IGlobalizationPreferencesStatics, gstat)
static HRESULT STDMETHODCALLTYPE gstat_calendars(IGlobalizationPreferencesStatics *s, __FIVectorView_1_HSTRING **out) {
    (void)s;
    CHECK_OUT(out);
    *out = NULL;
    const WCHAR *name;
    switch (locale_number(LOCALE_ICALENDARTYPE, CAL_GREGORIAN)) {
    case CAL_JAPAN: name = L"JapaneseCalendar"; break;
    case CAL_TAIWAN: name = L"TaiwanCalendar"; break;
    case CAL_KOREA: name = L"KoreanCalendar"; break;
    case CAL_HIJRI: name = L"HijriCalendar"; break;
    case CAL_THAI: name = L"ThaiCalendar"; break;
    case CAL_HEBREW: name = L"HebrewCalendar"; break;
    case CAL_PERSIAN: name = L"PersianCalendar"; break;
    case CAL_UMALQURA: name = L"UmAlQuraCalendar"; break;
    case CAL_JULIAN: name = L"JulianCalendar"; break;
    default: name = L"GregorianCalendar"; break;
    }
    return string_list(&name, 1, (void **)out);
}
static HRESULT STDMETHODCALLTYPE gstat_clocks(IGlobalizationPreferencesStatics *s, __FIVectorView_1_HSTRING **out) {
    (void)s;
    CHECK_OUT(out);
    *out = NULL;
    WCHAR format[80] = {0};
    BOOL twenty_four = FALSE;
    if (GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_STIMEFORMAT, format, ARRAYSIZE(format)))
        for (const WCHAR *p = format; *p && !twenty_four; ++p)
            twenty_four = *p == L'H';
    const WCHAR *name = twenty_four ? L"24HourClock" : L"12HourClock";
    return string_list(&name, 1, (void **)out);
}
static HRESULT STDMETHODCALLTYPE gstat_currencies(IGlobalizationPreferencesStatics *s, __FIVectorView_1_HSTRING **out) {
    (void)s;
    CHECK_OUT(out);
    *out = NULL;
    WCHAR currency[16] = {0};
    if (!GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_SINTLSYMBOL, currency, ARRAYSIZE(currency)) || !currency[0])
        return string_list(NULL, 0, (void **)out);
    const WCHAR *name = currency;
    return string_list(&name, 1, (void **)out);
}
static HRESULT STDMETHODCALLTYPE gstat_languages(IGlobalizationPreferencesStatics *s, __FIVectorView_1_HSTRING **out) {
    (void)s;
    CHECK_OUT(out);
    *out = NULL;
    ULONG count = 0, chars = 0;
    WCHAR *list = NULL;
    if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, NULL, &chars) && chars) {
        list = alloc_zero(chars * sizeof(WCHAR));
        if (!list)
            return E_OUTOFMEMORY;
        if (!GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, list, &chars))
            count = 0;
    }
    WCHAR fallback[LOCALE_NAME_MAX_LENGTH] = {0};
    if (!count && GetUserDefaultLocaleName(fallback, ARRAYSIZE(fallback))) {
        dispose_memory(list);
        list = NULL;
        const WCHAR *name = fallback;
        return string_list(&name, 1, (void **)out);
    }
    const WCHAR **names = alloc_zero((count ? count : 1) * sizeof(WCHAR *));
    if (!names) {
        dispose_memory(list);
        return E_OUTOFMEMORY;
    }
    UINT32 n = 0;
    for (WCHAR *p = list; p && *p && n < count; p += lstrlenW(p) + 1)
        names[n++] = p;
    HRESULT hr = string_list(names, n, (void **)out);
    dispose_memory(names);
    dispose_memory(list);
    return hr;
}
static HRESULT STDMETHODCALLTYPE gstat_region(IGlobalizationPreferencesStatics *s, HSTRING *out) {
    (void)s;
    WCHAR region[16] = {0};
    if (GetUserDefaultGeoName(region, ARRAYSIZE(region)) <= 0 || !region[0]) {
        GEOID id = GetUserGeoID(GEOCLASS_NATION);
        if (id == GEOID_NOT_AVAILABLE || GetGeoInfoW(id, GEO_ISO2, region, ARRAYSIZE(region), 0) <= 0)
            lstrcpyW(region, L"ZZ");
    }
    return make_string(region, out);
}
/* LOCALE_IFIRSTDAYOFWEEK 以星期一為 0；Windows.Globalization.DayOfWeek 以星期日為 0。 */
static HRESULT STDMETHODCALLTYPE gstat_week(IGlobalizationPreferencesStatics *s, __x_ABI_CWindows_CGlobalization_CDayOfWeek *out) {
    (void)s;
    CHECK_OUT(out);
    *out = (__x_ABI_CWindows_CGlobalization_CDayOfWeek)((locale_number(LOCALE_IFIRSTDAYOFWEEK, 6) % 7 + 1) % 7);
    return S_OK;
}
static const IGlobalizationPreferencesStaticsVtbl gstat_vt = {INSPECT_SLOTS(gstat), gstat_calendars, gstat_clocks,
                                                              gstat_currencies,     gstat_languages, gstat_region, gstat_week};
static const Binding globalization_factory_bindings[] = {{&iid_activation, &activation_none_vt}, {&iid_globalization, &gstat_vt}};

/* ---- AccessibilitySettings：高對比狀態與配色名稱讀自與 user32 佈景主題相同的登錄值 ---- */
typedef struct {
    Object base;
    EventList changed;
} Accessibility;
static void destroy_accessibility(Object *o) { event_clear(&((Accessibility *)o)->changed); }
static BOOL high_contrast_on(void) {
    static const WCHAR key[] = L"Control Panel\\Accessibility\\HighContrast";
    DWORD number = 0, bytes = sizeof(number);
    if (RegGetValueW(HKEY_CURRENT_USER, key, L"Flags", RRF_RT_REG_DWORD, NULL, &number, &bytes) == ERROR_SUCCESS)
        return (number & HCF_HIGHCONTRASTON) != 0;
    WCHAR text[16] = {0};
    bytes = sizeof(text);
    if (RegGetValueW(HKEY_CURRENT_USER, key, L"Flags", RRF_RT_REG_SZ, NULL, text, &bytes) != ERROR_SUCCESS)
        return FALSE;
    unsigned last = 0;
    for (const WCHAR *p = text; *p; ++p) {
        if (*p < L'0' || *p > L'9')
            return FALSE;
        last = (unsigned)(*p - L'0');
    }
    return (last & 1) != 0; /* 十進位字串的最低位元由最後一個數字決定。 */
}
INSPECT_METHODS(IAccessibilitySettings, acc)
static HRESULT STDMETHODCALLTYPE acc_high_contrast(IAccessibilitySettings *s, boolean *out) {
    (void)s;
    CHECK_OUT(out);
    *out = high_contrast_on() ? TRUE : FALSE;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE acc_scheme(IAccessibilitySettings *s, HSTRING *out) {
    (void)s;
    CHECK_OUT(out);
    *out = NULL;
    if (!high_contrast_on())
        return S_OK; /* 未啟用高對比時配色名稱為空字串。 */
    WCHAR scheme[MAX_PATH] = {0};
    DWORD bytes = sizeof(scheme);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Accessibility\\HighContrast", L"High Contrast Scheme", RRF_RT_REG_SZ,
                     NULL, scheme, &bytes) != ERROR_SUCCESS)
        lstrcpyW(scheme, L"High Contrast Black");
    return make_string(scheme, out);
}
static HRESULT STDMETHODCALLTYPE acc_add_changed(IAccessibilitySettings *s, __FITypedEventHandler_2_Windows__CUI__CViewManagement__CAccessibilitySettings_IInspectable *handler,
                                                 EventRegistrationToken *token) {
    return event_add(&((Accessibility *)owner(s))->changed, (IUnknown *)handler, token);
}
static HRESULT STDMETHODCALLTYPE acc_remove_changed(IAccessibilitySettings *s, EventRegistrationToken token) {
    return event_remove(&((Accessibility *)owner(s))->changed, token);
}
static const IAccessibilitySettingsVtbl acc_vt = {INSPECT_SLOTS(acc), acc_high_contrast, acc_scheme, acc_add_changed, acc_remove_changed};
static const Binding accessibility_bindings[] = {{&iid_accessibility, &acc_vt}};
static HRESULT STDMETHODCALLTYPE accessibility_activate(IActivationFactory *s, IInspectable **out) {
    (void)s;
    CHECK_OUT(out);
    *out = NULL;
    Accessibility *a = make_object(sizeof(Accessibility), accessibility_bindings, 1, L"Windows.UI.ViewManagement.AccessibilitySettings",
                                   destroy_accessibility);
    if (!a)
        return E_OUTOFMEMORY;
    InitializeSRWLock(&a->changed.lock);
    return publish(&a->base, &iid_inspectable, (void **)out);
}
static const IActivationFactoryVtbl accessibility_factory_vt = {INSPECT_SLOTS(activation), accessibility_activate};
static const Binding accessibility_factory_bindings[] = {{&iid_activation, &accessibility_factory_vt}};

/* ---- ClosedCaptionProperties：未自訂時全部為 Default，計算色為系統預設的白字黑底 ---- */
INSPECT_METHODS(IClosedCaptionPropertiesStatics, ccap)
static HRESULT STDMETHODCALLTYPE ccap_enum(IClosedCaptionPropertiesStatics *s, INT32 *out) {
    (void)s;
    CHECK_OUT(out);
    *out = 0; /* ClosedCaptionColor／Opacity／Size／Style／EdgeEffect 的 Default 皆為 0。 */
    return S_OK;
}
static HRESULT caption_color(__x_ABI_CWindows_CUI_CColor *out, BYTE value) {
    CHECK_OUT(out);
    out->A = 0xff;
    out->R = out->G = out->B = value;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE ccap_font_color(IClosedCaptionPropertiesStatics *s, __x_ABI_CWindows_CUI_CColor *out) {
    (void)s;
    return caption_color(out, 0xff);
}
static HRESULT STDMETHODCALLTYPE ccap_black(IClosedCaptionPropertiesStatics *s, __x_ABI_CWindows_CUI_CColor *out) {
    (void)s;
    return caption_color(out, 0);
}
#define CCAP_ENUM (void *)ccap_enum
static const IClosedCaptionPropertiesStaticsVtbl ccap_vt = {
    INSPECT_SLOTS(ccap), CCAP_ENUM, ccap_font_color, CCAP_ENUM, CCAP_ENUM, CCAP_ENUM, CCAP_ENUM,
    CCAP_ENUM,           ccap_black, CCAP_ENUM,      CCAP_ENUM, ccap_black, CCAP_ENUM,
};
static const Binding caption_factory_bindings[] = {{&iid_activation, &activation_none_vt}, {&iid_caption_statics, &ccap_vt}};

/* ---- Package：本程序沒有套件身分，Package.Current 與 GetCurrentPackageId 一樣回 APPMODEL_ERROR_NO_PACKAGE ---- */
INSPECT_METHODS(IPackageStatics, pstat)
static HRESULT STDMETHODCALLTYPE pstat_current(IPackageStatics *s, IInspectable **out) {
    (void)s;
    CHECK_OUT(out);
    *out = NULL;
    return HRESULT_FROM_WIN32(APPMODEL_ERROR_NO_PACKAGE); /* 引擎不指派套件身分，與 GetCurrentPackageFullName 相同。 */
}
static const IPackageStaticsVtbl pstat_vt = {INSPECT_SLOTS(pstat), pstat_current};
static const Binding package_factory_bindings[] = {{&iid_activation, &activation_none_vt}, {&iid_package_statics, &pstat_vt}};

/* ---- ThreadPool.RunAsync：工作項目送入程序執行緒池，IAsyncAction 依 WinRT 非同步狀態機回報 ---- */
typedef struct {
    Object base;
    Binding binding[2];
    SRWLOCK lock;
    IWorkItemHandler *work;
    IAsyncActionCompletedHandler *completed;
    AsyncStatus status;
    HRESULT error;
    BOOL assigned, fired, closed;
    UINT32 id;
} Action;
static void destroy_action(Object *o) {
    Action *a = (Action *)o;
    if (a->work)
        IWorkItemHandler_Release(a->work);
    if (a->completed)
        IAsyncActionCompletedHandler_Release(a->completed);
}
/* 觸發 Completed 後不再保留處理常式（assigned 仍為 TRUE，不能重新指派）：處理常式常捕捉作業本身或其擁有者，
   而作業可能被長期持有（例如 DispatcherQueue 的 ShutdownQueueAsync），保留會形成循環引用。 */
static void action_fire(Action *a) {
    AcquireSRWLockExclusive(&a->lock);
    a->fired = TRUE;
    IAsyncActionCompletedHandler *handler = a->completed; /* 取走作業持有的引用 */
    a->completed = NULL;
    AsyncStatus status = a->status;
    ReleaseSRWLockExclusive(&a->lock);
    if (handler) {
        IAsyncActionCompletedHandler_Invoke(handler, (IAsyncAction *)&a->base.view[0], status);
        IAsyncActionCompletedHandler_Release(handler);
    }
}
static VOID CALLBACK action_run(PTP_CALLBACK_INSTANCE instance, PVOID context) {
    (void)instance;
    Action *a = context;
    AcquireSRWLockShared(&a->lock);
    BOOL canceled = a->status == Canceled;
    ReleaseSRWLockShared(&a->lock);
    if (!canceled) {
        /* WinRT 執行緒池的工作執行緒屬於 MTA。 */
        HRESULT init = CoInitializeEx(NULL, COINIT_MULTITHREADED);
        HRESULT hr = IWorkItemHandler_Invoke(a->work, (IAsyncAction *)&a->base.view[0]);
        if (SUCCEEDED(init))
            CoUninitialize();
        AcquireSRWLockExclusive(&a->lock);
        if (a->status == Started) {
            a->status = FAILED(hr) ? Error : Completed;
            a->error = hr;
        }
        ReleaseSRWLockExclusive(&a->lock);
    }
    /* 工作結束即釋放處理常式，避免處理常式捕捉 IAsyncAction 時形成循環引用。 */
    AcquireSRWLockExclusive(&a->lock);
    IWorkItemHandler *work = a->work;
    a->work = NULL;
    ReleaseSRWLockExclusive(&a->lock);
    if (work)
        IWorkItemHandler_Release(work);
    action_fire(a);
    drop(&a->base);
}
#define ACTION(s) ((Action *)owner(s))
static HRESULT STDMETHODCALLTYPE action_put_completed(IAsyncAction *s, IAsyncActionCompletedHandler *handler) {
    Action *a = ACTION(s);
    if (!handler)
        return E_INVALIDARG;
    AcquireSRWLockExclusive(&a->lock);
    HRESULT hr = a->closed ? E_ILLEGAL_METHOD_CALL : a->assigned ? E_ILLEGAL_DELEGATE_ASSIGNMENT : S_OK;
    BOOL fire = FALSE;
    AsyncStatus status = a->status;
    if (SUCCEEDED(hr)) {
        a->assigned = TRUE;
        IAsyncActionCompletedHandler_AddRef(handler);
        fire = a->fired; /* 已完成的作業在指定處理常式時立即通知，之後不保留處理常式。 */
        if (!fire)
            a->completed = handler;
    }
    ReleaseSRWLockExclusive(&a->lock);
    if (fire) {
        IAsyncActionCompletedHandler_Invoke(handler, s, status);
        IAsyncActionCompletedHandler_Release(handler);
    }
    return hr;
}
static HRESULT STDMETHODCALLTYPE action_get_completed(IAsyncAction *s, IAsyncActionCompletedHandler **out) {
    Action *a = ACTION(s);
    CHECK_OUT(out);
    AcquireSRWLockShared(&a->lock);
    *out = a->completed;
    if (*out)
        IAsyncActionCompletedHandler_AddRef(*out);
    HRESULT hr = a->closed ? E_ILLEGAL_METHOD_CALL : S_OK;
    ReleaseSRWLockShared(&a->lock);
    return hr;
}
static HRESULT STDMETHODCALLTYPE action_results(IAsyncAction *s) {
    Action *a = ACTION(s);
    AcquireSRWLockShared(&a->lock);
    HRESULT hr = a->closed ? E_ILLEGAL_METHOD_CALL : a->status == Completed ? S_OK : a->status == Error ? a->error : E_ILLEGAL_METHOD_CALL;
    ReleaseSRWLockShared(&a->lock);
    return hr;
}
INSPECT_METHODS(IAsyncAction, action)
INSPECT_METHODS(IAsyncInfo, ainfo)
static HRESULT STDMETHODCALLTYPE ainfo_id(IAsyncInfo *s, UINT32 *out) {
    CHECK_OUT(out);
    *out = ACTION(s)->id;
    return ACTION(s)->closed ? E_ILLEGAL_METHOD_CALL : S_OK;
}
static HRESULT STDMETHODCALLTYPE ainfo_status(IAsyncInfo *s, AsyncStatus *out) {
    Action *a = ACTION(s);
    CHECK_OUT(out);
    AcquireSRWLockShared(&a->lock);
    *out = a->status;
    HRESULT hr = a->closed ? E_ILLEGAL_METHOD_CALL : S_OK;
    ReleaseSRWLockShared(&a->lock);
    return hr;
}
static HRESULT STDMETHODCALLTYPE ainfo_error(IAsyncInfo *s, HRESULT *out) {
    Action *a = ACTION(s);
    CHECK_OUT(out);
    AcquireSRWLockShared(&a->lock);
    *out = a->status == Error ? a->error : a->status == Canceled ? HRESULT_FROM_WIN32(ERROR_CANCELLED) : S_OK;
    HRESULT hr = a->closed ? E_ILLEGAL_METHOD_CALL : S_OK;
    ReleaseSRWLockShared(&a->lock);
    return hr;
}
/* 執行中取消：狀態立即成為 Canceled；尚未開始的工作項目不再呼叫，已在執行者由處理常式自行查詢 Status。 */
static HRESULT STDMETHODCALLTYPE ainfo_cancel(IAsyncInfo *s) {
    Action *a = ACTION(s);
    AcquireSRWLockExclusive(&a->lock);
    HRESULT hr = a->closed ? E_ILLEGAL_METHOD_CALL : S_OK;
    if (SUCCEEDED(hr) && a->status == Started)
        a->status = Canceled;
    ReleaseSRWLockExclusive(&a->lock);
    return hr;
}
static HRESULT STDMETHODCALLTYPE ainfo_close(IAsyncInfo *s) {
    Action *a = ACTION(s);
    AcquireSRWLockExclusive(&a->lock);
    HRESULT hr = S_OK;
    if (!a->closed && (a->status == Started || !a->fired))
        hr = E_ILLEGAL_STATE_CHANGE;
    else
        a->closed = TRUE;
    ReleaseSRWLockExclusive(&a->lock);
    return hr;
}
static const IAsyncActionVtbl action_vt = {INSPECT_SLOTS(action), action_put_completed, action_get_completed, action_results};
static const IAsyncInfoVtbl ainfo_vt = {INSPECT_SLOTS(ainfo), ainfo_id, ainfo_status, ainfo_error, ainfo_cancel, ainfo_close};
static HRESULT run_work_item(IWorkItemHandler *handler, WorkItemPriority priority, WorkItemOptions options, IAsyncAction **out) {
    CHECK_OUT(out);
    *out = NULL;
    if (!handler)
        return E_INVALIDARG;
    if (priority != WorkItemPriority_Low && priority != WorkItemPriority_Normal && priority != WorkItemPriority_High)
        return E_INVALIDARG;
    if (options != WorkItemOptions_None && options != WorkItemOptions_TimeSliced)
        return E_INVALIDARG;
    Action *a = make_object(sizeof(Action), NULL, 0, L"Windows.Foundation.IAsyncAction", destroy_action);
    if (!a)
        return E_OUTOFMEMORY;
    a->binding[0] = (Binding){&iid_async_action, &action_vt};
    a->binding[1] = (Binding){&iid_async_info, &ainfo_vt};
    rebind(&a->base, a->binding, 2);
    InitializeSRWLock(&a->lock);
    a->status = Started;
    a->id = (UINT32)InterlockedIncrement(&async_ids);
    IWorkItemHandler_AddRef(handler);
    a->work = handler;
    HRESULT hr = query(&a->base, &iid_async_action, (void **)out);
    /* 建構時的引用交給工作項目，由 action_run 結束時釋放。優先權與時間分割是排程提示，執行緒池以一般優先權排入。 */
    if (SUCCEEDED(hr) && !TrySubmitThreadpoolCallback(action_run, a, NULL)) {
        hr = HRESULT_FROM_WIN32(GetLastError());
        IAsyncAction_Release(*out);
        *out = NULL;
    }
    if (FAILED(hr))
        drop(&a->base);
    return hr;
}
INSPECT_METHODS(IThreadPoolStatics, tpool)
static HRESULT STDMETHODCALLTYPE tpool_run(IThreadPoolStatics *s, IWorkItemHandler *handler, IAsyncAction **out) {
    (void)s;
    return run_work_item(handler, WorkItemPriority_Normal, WorkItemOptions_None, out);
}
static HRESULT STDMETHODCALLTYPE tpool_run_priority(IThreadPoolStatics *s, IWorkItemHandler *handler, WorkItemPriority priority, IAsyncAction **out) {
    (void)s;
    return run_work_item(handler, priority, WorkItemOptions_None, out);
}
static HRESULT STDMETHODCALLTYPE tpool_run_options(IThreadPoolStatics *s, IWorkItemHandler *handler, WorkItemPriority priority,
                                                   WorkItemOptions options, IAsyncAction **out) {
    (void)s;
    return run_work_item(handler, priority, options, out);
}
static const IThreadPoolStaticsVtbl tpool_vt = {INSPECT_SLOTS(tpool), tpool_run, tpool_run_priority, tpool_run_options};
static const Binding thread_pool_factory_bindings[] = {{&iid_activation, &activation_none_vt}, {&iid_thread_pool, &tpool_vt}};
