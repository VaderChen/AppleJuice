// CDataExchange 與 DDX_／DDV_ 對話方塊資料交換、驗證（數值、字串、清單、組合方塊、按鈕、捲軸、滑桿、IP、GUID、DECIMAL）。

enum {
    mfc_idp_parse_int = 0xf110, mfc_idp_parse_real = 0xf111, mfc_idp_parse_int_range = 0xf112,
    mfc_idp_parse_real_range = 0xf113, mfc_idp_parse_string_size = 0xf114, mfc_idp_parse_radio_button = 0xf115,
    mfc_idp_parse_byte = 0xf116, mfc_idp_parse_uint = 0xf117, mfc_idp_parse_guid = 0xf11a,
    mfc_flt_dig = 6, mfc_dbl_dig = 15,
};

// _snwscanf_s：安全版且沿用舊式寬字元格式語義。
static int scan_wide(const WCHAR *buffer, size_t count, const WCHAR *format, ...) {
    va_list args;
    va_start(args, format);
    const int fields = __stdio_common_vswscanf(1 | 2, buffer, count, format, NULL, args);
    va_end(args);
    return fields;
}

// ---- CDataExchange ----

MfcDataExchange *__attribute__((thiscall)) MfcDataExchangeConstruct(MfcDataExchange *exchange, MfcWindow *window,
                                                                    BOOL save) {
    exchange->save = save;
    exchange->window = window;
    exchange->last_control = 0;
    return exchange;
}

// 驗證失敗：把焦點放回最後準備的控制項（編輯框全選），再以 CUserException 中止 DoDataExchange。
void __attribute__((thiscall, noreturn)) MfcDataExchangeFail(MfcDataExchange *exchange) {
    if (exchange->save && exchange->last_control) {
        HWND control = NULL;
        MfcWindowGetDialogItemHandle(exchange->window, (int)exchange->last_control, &control);
        if (control) {
            SetFocus(control);
            if (exchange->edit_last_control)
                SendMessageW(control, EM_SETSEL, 0, -1);
        }
    }
    AfxThrowUserException();
}

HWND __attribute__((thiscall)) MfcDataExchangePrepareCtrl(MfcDataExchange *exchange, int id) {
    HWND control = NULL;
    MfcWindowGetDialogItemHandle(exchange->window, id, &control);
    // 沒有視窗的項目只能是 OLE 控制項站台。
    if (!control && !MfcWindowGetOleControlSite(exchange->window, (UINT)id))
        AfxThrowNotSupportedException();
    exchange->edit_last_control = FALSE;
    exchange->last_control = (UINT)id;
    return control;
}

HWND __attribute__((thiscall)) MfcDataExchangePrepareEditCtrl(MfcDataExchange *exchange, int id) {
    const HWND control = MfcDataExchangePrepareCtrl(exchange, id);
    exchange->edit_last_control = TRUE;
    return control;
}

MfcControlSite *__attribute__((thiscall)) MfcDataExchangePrepareOleCtrl(MfcDataExchange *exchange, int id) {
    MfcControlSite *site = MfcWindowGetOleControlSite(exchange->window, (UINT)id);
    if (!site)
        AfxThrowNotSupportedException();
    exchange->edit_last_control = FALSE;
    exchange->last_control = (UINT)id;
    return site;
}

static HWND dialog_item(const MfcDataExchange *exchange, int id) {
    HWND control = NULL;
    MfcWindowGetDialogItemHandle(exchange->window, id, &control);
    return control;
}

static void __attribute__((noreturn)) fail_with_prompt(MfcDataExchange *exchange, UINT prompt) {
    MfcAfxMessageBoxResource(prompt, 0, (UINT)-1);
    MfcDataExchangeFail(exchange);
}

typedef struct MfcFormattedPrompt { const WCHAR *first, *second; UINT id; MfcString text; } MfcFormattedPrompt;
static void show_formatted_prompt(void *context) {
    MfcFormattedPrompt *call = context;
    if (call->second)
        MfcAfxFormatString2(&call->text, call->id, call->first, call->second);
    else if (call->first)
        MfcAfxFormatString1(&call->text, call->id, call->first);
    else
        MfcAfxFormatStringsResource(&call->text, call->id, NULL, 0);
    MfcAfxMessageBoxText(call->text.characters, MB_ICONEXCLAMATION, call->id);
}

// 以資源字串代入參數後提示（暫存 CString 在例外展開時釋放），再中止資料交換。
static void __attribute__((noreturn)) fail_formatted(MfcDataExchange *exchange, UINT id, const WCHAR *first,
                                                      const WCHAR *second) {
    MfcFormattedPrompt call = {first, second, id, {NULL}};
    MfcStringInit(&call.text);
    const void *info = NULL;
    MfcException *exception = mfc_call_guarded(show_formatted_prompt, &call, &info);
    MfcStringDestroy(&call.text);
    if (exception)
        mfc_rethrow(exception, info);
    MfcDataExchangeFail(exchange);
}

void WINAPI __attribute__((noreturn)) AfxFailMaxChars(MfcDataExchange *exchange, int count) {
    WCHAR text[32];
    format_wide(text, ARRAYSIZE(text), ARRAYSIZE(text) - 1, L"%d", count);
    fail_formatted(exchange, mfc_idp_parse_string_size, text, NULL);
}

void WINAPI __attribute__((noreturn)) AfxFailRadio(MfcDataExchange *exchange) {
    fail_formatted(exchange, mfc_idp_parse_radio_button, NULL, NULL);
}

// ---- DDX_Text：數值以 64 字元緩衝區依格式掃描或輸出 ----

// 儲存時可變引數是目標指標，載入時是值本身。
void __cdecl MfcAfxDdxTextWithFormat(MfcDataExchange *exchange, int id, const WCHAR *format, UINT prompt, ...) {
    va_list args;
    va_start(args, prompt);
    const HWND control = MfcDataExchangePrepareCtrl(exchange, id);
    exchange->edit_last_control = TRUE;
    WCHAR text[64];
    if (exchange->save) {
        void *target = va_arg(args, void *);
        va_end(args);
        GetWindowTextW(control, text, ARRAYSIZE(text));
        if (scan_wide(text, ARRAYSIZE(text), format, target) != 1)
            fail_with_prompt(exchange, prompt);
        return;
    }
    __stdio_common_vsnwprintf_s(printf_legacy_wide, text, ARRAYSIZE(text), ARRAYSIZE(text) - 1, format, NULL, args);
    va_end(args);
    AfxSetWindowText(control, text);
}

void WINAPI MfcDdxTextLongLong(MfcDataExchange *exchange, int id, LONGLONG *value) {
    if (exchange->save)
        MfcAfxDdxTextWithFormat(exchange, id, L"%I64d", mfc_idp_parse_int, value);
    else
        MfcAfxDdxTextWithFormat(exchange, id, L"%I64d", mfc_idp_parse_int, *value);
}

void WINAPI MfcDdxTextULongLong(MfcDataExchange *exchange, int id, ULONGLONG *value) {
    if (exchange->save)
        MfcAfxDdxTextWithFormat(exchange, id, L"%I64u", mfc_idp_parse_uint, value);
    else
        MfcAfxDdxTextWithFormat(exchange, id, L"%I64u", mfc_idp_parse_uint, *value);
}

void WINAPI MfcDdxTextByte(MfcDataExchange *exchange, int id, BYTE *value) {
    int number = *value;
    if (!exchange->save) {
        MfcAfxDdxTextWithFormat(exchange, id, L"%u", mfc_idp_parse_byte, number);
        return;
    }
    MfcAfxDdxTextWithFormat(exchange, id, L"%u", mfc_idp_parse_byte, &number);
    if (number > 255)
        fail_with_prompt(exchange, mfc_idp_parse_byte);
    *value = (BYTE)number;
}

void WINAPI MfcDdxTextShort(MfcDataExchange *exchange, int id, short *value) {
    if (exchange->save)
        MfcAfxDdxTextWithFormat(exchange, id, L"%hd", mfc_idp_parse_int, value);
    else
        MfcAfxDdxTextWithFormat(exchange, id, L"%hd", mfc_idp_parse_int, (int)*value);
}

void WINAPI MfcDdxTextInt(MfcDataExchange *exchange, int id, int *value) {
    if (exchange->save)
        MfcAfxDdxTextWithFormat(exchange, id, L"%d", mfc_idp_parse_int, value);
    else
        MfcAfxDdxTextWithFormat(exchange, id, L"%d", mfc_idp_parse_int, *value);
}

void WINAPI MfcDdxTextUInt(MfcDataExchange *exchange, int id, UINT *value) {
    if (exchange->save)
        MfcAfxDdxTextWithFormat(exchange, id, L"%u", mfc_idp_parse_uint, value);
    else
        MfcAfxDdxTextWithFormat(exchange, id, L"%u", mfc_idp_parse_uint, *value);
}

void WINAPI MfcDdxTextLong(MfcDataExchange *exchange, int id, long *value) {
    if (exchange->save)
        MfcAfxDdxTextWithFormat(exchange, id, L"%ld", mfc_idp_parse_int, value);
    else
        MfcAfxDdxTextWithFormat(exchange, id, L"%ld", mfc_idp_parse_int, *value);
}

void WINAPI MfcDdxTextDWord(MfcDataExchange *exchange, int id, DWORD *value) {
    if (exchange->save)
        MfcAfxDdxTextWithFormat(exchange, id, L"%lu", mfc_idp_parse_uint, value);
    else
        MfcAfxDdxTextWithFormat(exchange, id, L"%lu", mfc_idp_parse_uint, *value);
}

// 浮點數：儲存時以 %lf 掃描（float 依 FLT_DIG 判斷寬度），載入時以 %.*g 依有效位數輸出。
void WINAPI AfxTextFloatFormat(MfcDataExchange *exchange, int id, void *data, double value, int digits) {
    MfcDataExchangePrepareCtrl(exchange, id);
    exchange->edit_last_control = TRUE;
    const HWND control = dialog_item(exchange, id);
    WCHAR text[400];
    if (exchange->save) {
        double parsed;
        GetWindowTextW(control, text, ARRAYSIZE(text));
        if (scan_wide(text, ARRAYSIZE(text), L"%lf", &parsed) != 1)
            fail_with_prompt(exchange, mfc_idp_parse_real);
        if (digits == mfc_flt_dig)
            *(float *)data = (float)parsed;
        else
            *(double *)data = parsed;
        return;
    }
    format_wide(text, ARRAYSIZE(text), ARRAYSIZE(text) - 1, L"%.*g", digits, value);
    AfxSetWindowText(control, text);
}

void WINAPI MfcDdxTextFloat(MfcDataExchange *exchange, int id, float *value) {
    AfxTextFloatFormat(exchange, id, value, *value, mfc_flt_dig);
}

void WINAPI MfcDdxTextDouble(MfcDataExchange *exchange, int id, double *value) {
    AfxTextFloatFormat(exchange, id, value, *value, mfc_dbl_dig);
}

void WINAPI MfcDdxTextString(MfcDataExchange *exchange, int id, MfcString *value) {
    const HWND control = MfcDataExchangePrepareCtrl(exchange, id);
    exchange->edit_last_control = TRUE;
    if (exchange->save) {
        const int length = GetWindowTextLengthW(control);
        GetWindowTextW(control, MfcStringGetBufferSetLengthW(value, length), length + 1);
        MfcStringReleaseBufferW(value, -1);
    } else {
        AfxSetWindowText(control, value->characters);
    }
}

void WINAPI MfcDdxTextBuffer(MfcDataExchange *exchange, int id, LPWSTR value, int count) {
    const HWND control = MfcDataExchangePrepareCtrl(exchange, id);
    exchange->edit_last_control = TRUE;
    if (exchange->save)
        GetWindowTextW(control, value, count);
    else
        AfxSetWindowText(control, value);
}

static void read_window_text(HWND control, MfcString *text) {
    const int length = GetWindowTextLengthW(control);
    GetWindowTextW(control, MfcStringGetBufferSetLengthW(text, length), length + 1);
    MfcStringReleaseBufferW(text, -1);
}

typedef struct MfcParsedText { HWND control; void *value; HRESULT result; MfcString text; } MfcParsedText;
static void parse_guid_text(void *context) {
    MfcParsedText *call = context;
    read_window_text(call->control, &call->text);
    call->result = CLSIDFromString(call->text.characters, call->value);
}

static HRESULT parse_window_text(HWND control, void *value, MfcGuardedCall parser) {
    MfcParsedText call = {control, value, E_FAIL, {NULL}};
    MfcStringInit(&call.text);
    const void *info = NULL;
    MfcException *exception = mfc_call_guarded(parser, &call, &info);
    MfcStringDestroy(&call.text);
    if (exception)
        mfc_rethrow(exception, info);
    return call.result;
}

void WINAPI MfcDdxTextGuid(MfcDataExchange *exchange, int id, GUID *value) {
    MfcDataExchangePrepareEditCtrl(exchange, id);
    const HWND control = dialog_item(exchange, id);
    if (exchange->save) {
        if (FAILED(parse_window_text(control, value, parse_guid_text)))
            fail_with_prompt(exchange, mfc_idp_parse_guid);
        return;
    }
    WCHAR text[64];
    if (!StringFromGUID2(value, text, ARRAYSIZE(text)))
        text[0] = 0;
    AfxSetWindowText(control, text);
}

static void parse_decimal_text(void *context) {
    MfcParsedText *call = context;
    read_window_text(call->control, &call->text);
    BSTR text = SysAllocString(call->text.characters);
    call->result = text ? VarDecFromStr(text, GetThreadLocale(), 0, call->value) : E_OUTOFMEMORY;
    SysFreeString(text);
}

void WINAPI MfcDdxTextDecimal(MfcDataExchange *exchange, int id, DECIMAL *value) {
    MfcDataExchangePrepareEditCtrl(exchange, id);
    const HWND control = dialog_item(exchange, id);
    if (exchange->save) {
        if (FAILED(parse_window_text(control, value, parse_decimal_text)))
            fail_with_prompt(exchange, mfc_idp_parse_real);
        return;
    }
    BSTR text = NULL;
    if (SUCCEEDED(VarBstrFromDec(value, GetThreadLocale(), 0, &text))) {
        AfxSetWindowText(control, text);
        SysFreeString(text);
    }
}

// ---- 按鈕、清單、組合方塊、捲軸、滑桿與 IP 位址 ----

void WINAPI MfcDdxCheck(MfcDataExchange *exchange, int id, int *value) {
    MfcDataExchangePrepareCtrl(exchange, id);
    const HWND control = dialog_item(exchange, id);
    if (exchange->save) {
        *value = (int)SendMessageW(control, BM_GETCHECK, 0, 0);
        return;
    }
    if (*value < 0 || *value > BST_INDETERMINATE)
        *value = BST_UNCHECKED;
    SendMessageW(control, BM_SETCHECK, (WPARAM)*value, 0);
}

// 從群組第一個按鈕到下一個 WS_GROUP 為止，依序編號單選按鈕。
void WINAPI MfcDdxRadio(MfcDataExchange *exchange, int id, int *value) {
    MfcDataExchangePrepareCtrl(exchange, id);
    HWND control = dialog_item(exchange, id);
    if (exchange->save)
        *value = -1;
    int index = 0;
    do {
        if (SendMessageW(control, WM_GETDLGCODE, 0, 0) & DLGC_RADIOBUTTON) {
            if (exchange->save) {
                if (SendMessageW(control, BM_GETCHECK, 0, 0))
                    *value = index;
            } else {
                SendMessageW(control, BM_SETCHECK, index == *value, 0);
            }
            ++index;
        }
        control = GetWindow(control, GW_HWNDNEXT);
    } while (control && !(GetWindowLongW(control, GWL_STYLE) & WS_GROUP));
}

static void exchange_selection(MfcDataExchange *exchange, int id, int *value, UINT get, UINT set) {
    MfcDataExchangePrepareCtrl(exchange, id);
    const HWND control = dialog_item(exchange, id);
    if (exchange->save)
        *value = (int)SendMessageW(control, get, 0, 0);
    else
        SendMessageW(control, set, (WPARAM)*value, 0);
}

void WINAPI MfcDdxLBIndex(MfcDataExchange *exchange, int id, int *value) {
    exchange_selection(exchange, id, value, LB_GETCURSEL, LB_SETCURSEL);
}

void WINAPI MfcDdxCBIndex(MfcDataExchange *exchange, int id, int *value) {
    exchange_selection(exchange, id, value, CB_GETCURSEL, CB_SETCURSEL);
}

void WINAPI MfcDdxLBString(MfcDataExchange *exchange, int id, MfcString *value) {
    MfcDataExchangePrepareCtrl(exchange, id);
    const HWND control = dialog_item(exchange, id);
    if (!exchange->save) {
        SendMessageW(control, LB_SELECTSTRING, (WPARAM)-1, (LPARAM)value->characters);
        return;
    }
    const LRESULT selection = SendMessageW(control, LB_GETCURSEL, 0, 0);
    if (selection != LB_ERR) {
        const int length = (int)SendMessageW(control, LB_GETTEXTLEN, (WPARAM)selection, 0);
        SendMessageW(control, LB_GETTEXT, (WPARAM)selection, (LPARAM)MfcStringGetBufferSetLengthW(value, length));
    } else {
        MfcStringEmptyW(value);
    }
    MfcStringReleaseBufferW(value, -1);
}

void WINAPI MfcDdxLBStringExact(MfcDataExchange *exchange, int id, MfcString *value) {
    MfcDataExchangePrepareCtrl(exchange, id);
    const HWND control = dialog_item(exchange, id);
    if (exchange->save) {
        MfcDdxLBString(exchange, id, value);
        return;
    }
    const LRESULT found = SendMessageW(control, LB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)value->characters);
    if (found >= 0)
        SendMessageW(control, LB_SETCURSEL, (WPARAM)found, 0);
}

// 下拉清單式組合方塊沒有編輯框，失敗時不全選文字。
static HWND prepare_combo_box(MfcDataExchange *exchange, int id) {
    const HWND control = dialog_item(exchange, id);
    const BOOL drop_list = (GetWindowLongW(control, GWL_STYLE) & 3) == CBS_DROPDOWNLIST;
    MfcDataExchangePrepareCtrl(exchange, id);
    if (!drop_list)
        exchange->edit_last_control = TRUE;
    return control;
}

void WINAPI MfcDdxCBString(MfcDataExchange *exchange, int id, MfcString *value) {
    const HWND control = prepare_combo_box(exchange, id);
    if (exchange->save) {
        const int length = GetWindowTextLengthW(control);
        if (length > 0) {
            GetWindowTextW(control, MfcStringGetBufferSetLengthW(value, length), length + 1);
        } else {
            // 部分組合方塊在清單選取時回報長度 0，仍以 255 字元緩衝區讀取。
            GetWindowTextW(control, string_prepare(value, 255, string_wide), 256);
        }
        MfcStringReleaseBufferW(value, -1);
        return;
    }
    if (SendMessageW(control, CB_SELECTSTRING, (WPARAM)-1, (LPARAM)value->characters) == CB_ERR)
        AfxSetWindowText(control, value->characters);
}

void WINAPI MfcDdxCBStringExact(MfcDataExchange *exchange, int id, MfcString *value) {
    const HWND control = prepare_combo_box(exchange, id);
    if (exchange->save) {
        MfcDdxCBString(exchange, id, value);
        return;
    }
    const LRESULT found = SendMessageW(control, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)value->characters);
    if (found < 0)
        AfxSetWindowText(control, value->characters);
    else
        SendMessageW(control, CB_SETCURSEL, (WPARAM)found, 0);
}

void WINAPI MfcDdxScroll(MfcDataExchange *exchange, int id, int *value) {
    MfcDataExchangePrepareCtrl(exchange, id);
    const HWND control = dialog_item(exchange, id);
    if (exchange->save)
        *value = GetScrollPos(control, SB_CTL);
    else
        SetScrollPos(control, SB_CTL, *value, TRUE);
}

void WINAPI MfcDdxSlider(MfcDataExchange *exchange, int id, int *value) {
    MfcDataExchangePrepareCtrl(exchange, id);
    const HWND control = dialog_item(exchange, id);
    if (exchange->save)
        *value = (int)SendMessageW(control, TBM_GETPOS, 0, 0);
    else
        SendMessageW(control, TBM_SETPOS, TRUE, *value);
}

void WINAPI MfcDdxIPAddress(MfcDataExchange *exchange, int id, DWORD *value) {
    MfcDataExchangePrepareCtrl(exchange, id);
    const HWND control = dialog_item(exchange, id);
    if (exchange->save)
        SendMessageW(control, IPM_GETADDRESS, 0, (LPARAM)value);
    else
        SendMessageW(control, IPM_SETADDRESS, 0, (LPARAM)*value);
}

// 尚未附加的 CWnd 子類別化對話方塊項目；項目沒有視窗時附加到 OLE 控制項站台。
void WINAPI MfcDdxControl(MfcDataExchange *exchange, int id, MfcWindow *control) {
    const MfcControlSiteLinks *site = (const MfcControlSiteLinks *)control->control_site;
    if (control->handle || (site && site->object))
        return;
    MfcDataExchangePrepareCtrl(exchange, id);
    const HWND handle = dialog_item(exchange, id);
    if (handle) {
        if (!MfcWindowSubclass(control, handle))
            AfxThrowNotSupportedException();
        if (exchange->window->handle != GetParent(control->handle))
            MfcWindowAttachControlSite(control, exchange->window, 0);
    } else if (MfcWindowGetOleControlSite(exchange->window, (UINT)id)) {
        MfcWindowAttachControlSite(control, exchange->window, (UINT)id);
    }
}

// ---- DDV_：只在儲存驗證時失敗；字串長度與滑桿範圍在載入時也設定控制項上限 ----

void WINAPI MfcDdvMaxChars(MfcDataExchange *exchange, const MfcString *value, int count) {
    if (exchange->save && string_data(value)->length > count)
        AfxFailMaxChars(exchange, count);
    if (exchange->last_control && exchange->edit_last_control) {
        const HWND control = dialog_item(exchange, (int)exchange->last_control);
        SendMessageW(control, EM_LIMITTEXT, (WPARAM)count, 0);
        SendMessageW(control, CB_LIMITTEXT, (WPARAM)count, 0);
    }
}

static void fail_min_max(MfcDataExchange *exchange, const WCHAR *format, ULONGLONG minimum, ULONGLONG maximum) {
    if (!exchange->save)
        return;
    WCHAR low[64], high[64];
    format_wide(low, ARRAYSIZE(low), ARRAYSIZE(low) - 1, format, minimum);
    format_wide(high, ARRAYSIZE(high), ARRAYSIZE(high) - 1, format, maximum);
    fail_formatted(exchange, mfc_idp_parse_int_range, low, high);
}

static void fail_min_max_real(MfcDataExchange *exchange, double minimum, double maximum, int digits) {
    if (!exchange->save)
        return;
    WCHAR low[32], high[32];
    format_wide(low, ARRAYSIZE(low), ARRAYSIZE(low) - 1, L"%.*g", digits, minimum);
    format_wide(high, ARRAYSIZE(high), ARRAYSIZE(high) - 1, L"%.*g", digits, maximum);
    fail_formatted(exchange, mfc_idp_parse_real_range, low, high);
}

void WINAPI MfcDdvMinMaxByte(MfcDataExchange *exchange, BYTE value, BYTE minimum, BYTE maximum) {
    if (value < minimum || value > maximum)
        fail_min_max(exchange, L"%I64u", minimum, maximum);
}

void WINAPI MfcDdvMinMaxShort(MfcDataExchange *exchange, short value, short minimum, short maximum) {
    if (value < minimum || value > maximum)
        fail_min_max(exchange, L"%I64d", (ULONGLONG)(LONGLONG)minimum, (ULONGLONG)(LONGLONG)maximum);
}

void WINAPI MfcDdvMinMaxInt(MfcDataExchange *exchange, int value, int minimum, int maximum) {
    if (value < minimum || value > maximum)
        fail_min_max(exchange, L"%I64d", (ULONGLONG)(LONGLONG)minimum, (ULONGLONG)(LONGLONG)maximum);
}

void WINAPI MfcDdvMinMaxUInt(MfcDataExchange *exchange, UINT value, UINT minimum, UINT maximum) {
    if (value < minimum || value > maximum)
        fail_min_max(exchange, L"%I64u", minimum, maximum);
}

void WINAPI MfcDdvMinMaxLongLong(MfcDataExchange *exchange, LONGLONG value, LONGLONG minimum, LONGLONG maximum) {
    if (value < minimum || value > maximum)
        fail_min_max(exchange, L"%I64d", (ULONGLONG)minimum, (ULONGLONG)maximum);
}

void WINAPI MfcDdvMinMaxULongLong(MfcDataExchange *exchange, ULONGLONG value, ULONGLONG minimum, ULONGLONG maximum) {
    if (value < minimum || value > maximum)
        fail_min_max(exchange, L"%I64u", minimum, maximum);
}

void WINAPI MfcDdvMinMaxFloat(MfcDataExchange *exchange, const float *value, float minimum, float maximum) {
    if (minimum > *value || maximum < *value)
        fail_min_max_real(exchange, minimum, maximum, mfc_flt_dig);
}

void WINAPI MfcDdvMinMaxDouble(MfcDataExchange *exchange, const double *value, double minimum, double maximum) {
    if (minimum > *value || maximum < *value)
        fail_min_max_real(exchange, minimum, maximum, mfc_dbl_dig);
}

// 滑桿：載入時值超出範圍不設定；其餘情況把範圍套到最後準備的滑桿並重繪。
void WINAPI MfcDdvMinMaxSlider(MfcDataExchange *exchange, DWORD value, DWORD minimum, DWORD maximum) {
    if (!exchange->save && (minimum > value || maximum < value))
        return;
    const HWND control = dialog_item(exchange, (int)exchange->last_control);
    SendMessageW(control, TBM_SETRANGEMIN, FALSE, (LPARAM)minimum);
    SendMessageW(control, TBM_SETRANGEMAX, TRUE, (LPARAM)maximum);
}
