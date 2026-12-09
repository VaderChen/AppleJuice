// ---- CWnd 主動式無障礙（MSAA）：巢狀介面、代理物件與無視窗控制項的子項處理 ----
//
// WM_GETOBJECT(OBJID_CLIENT) 時 CWnd::CreateAccessibleProxy 建立代理物件，把 CWnd 的 m_xAccessible／
// m_xAccessibleServer 兩個巢狀介面交給它，再以 LresultFromObject 交給用戶端。代理只持有弱參照：
// 視窗銷毀時以 SetServer(NULL, NULL) 切斷，代理先釋放時以 IAccessibleServer::SetProxy(NULL) 通知視窗。
// 巢狀介面的方法都切到視窗建立時的模組狀態，再呼叫 CWnd 的可覆寫虛擬函式（get_accName 等）。

static const IID accessible_proxy_id = {0x7a7d9dcf, 0xb7a1, 0x4019, {0x90, 0x31, 0x25, 0x82, 0x68, 0x84, 0x69, 0x80}};
static const IID accessible_server_id = {0x52c8fb5e, 0xd779, 0x4e77, {0xae, 0x9f, 0xf6, 0x11, 0xfa, 0x7e, 0x9d, 0x7a}};
static const IID accessible_dispatch_id = {0x00020400, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
static const IID accessible_ole_window_id = {0x00000114, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};

// ---- IDispatch：名稱對應與參數解讀（兩個巢狀介面與代理物件共用） ----

// DISPID_ACC_PARENT(-5000) 起依序排列；名稱比對不分大小寫，與自動化用戶端（指令碼）的慣例一致。
static const WCHAR *const accessible_member_names[] = {
    L"accParent",   L"accChildCount",       L"accChild",  L"accName",         L"accValue",
    L"accDescription", L"accRole",          L"accState",  L"accHelp",         L"accHelpTopic",
    L"accKeyboardShortcut", L"accFocus",    L"accSelection", L"accDefaultAction", L"accSelect",
    L"accLocation", L"accNavigate",         L"accHitTest", L"accDoDefaultAction",
};

static HRESULT accessible_ids_of_names(REFIID riid, LPOLESTR *names, UINT count, DISPID *ids) {
    if (!IsEqualGUID(riid, &dispatch_null_guid))
        return DISP_E_UNKNOWNINTERFACE;
    if (count && (!names || !ids))
        return E_INVALIDARG;
    HRESULT status = S_OK;
    for (UINT index = 0; index < count; ++index) {
        ids[index] = DISPID_UNKNOWN;
        // 第二個以後的名稱是參數名稱；這些成員不接受具名參數。
        for (UINT member = 0; index == 0 && names[0] && member < ARRAYSIZE(accessible_member_names); ++member)
            if (!lstrcmpiW(names[0], accessible_member_names[member]))
                ids[0] = DISPID_ACC_PARENT - (DISPID)member;
        if (ids[index] == DISPID_UNKNOWN)
            status = DISP_E_UNKNOWNNAME;
    }
    return status;
}

// 一次 Invoke 的參數：位置參數依 rgvarg 反序存放在具名參數之後；屬性設定值是具名的 DISPID_PROPERTYPUT。
typedef struct AccessibleCall {
    DISPPARAMS *params;
    UINT positional;
    UINT *arg_error;
    VARIANT temporary[6];
    UINT temporaries;
} AccessibleCall;

static VARIANT *accessible_argument(AccessibleCall *call, UINT index, UINT *slot) {
    if (index >= call->positional)
        return NULL;
    *slot = call->params->cArgs - 1 - index;
    VARIANT *value = &call->params->rgvarg[*slot];
    if (V_VT(value) == (VT_BYREF | VT_VARIANT) && V_VARIANTREF(value))
        value = V_VARIANTREF(value);
    // 省略的選用參數以 VT_ERROR／DISP_E_PARAMNOTFOUND 傳入。
    if (V_VT(value) == VT_ERROR && V_ERROR(value) == DISP_E_PARAMNOTFOUND)
        return NULL;
    return value;
}

static HRESULT accessible_mismatch(AccessibleCall *call, UINT slot, HRESULT status) {
    if (call->arg_error)
        *call->arg_error = slot;
    return status;
}

static VARIANT *accessible_temporary(AccessibleCall *call) {
    VARIANT *value = &call->temporary[call->temporaries++];
    VariantInit(value);
    return value;
}

// 轉成指定型別的暫存值（呼叫結束時一併清除）；source 為 NULL 表示參數省略。
static HRESULT accessible_convert(AccessibleCall *call, VARIANT *source, UINT slot, VARTYPE type, VARIANT **out) {
    VARIANT *value = accessible_temporary(call);
    const HRESULT status = VariantChangeType(value, source, 0, type);
    if (FAILED(status))
        return accessible_mismatch(call, slot, DISP_E_TYPEMISMATCH);
    *out = value;
    return S_OK;
}

// 選用的 varChild：省略或 VT_EMPTY 視為 CHILDID_SELF，其餘整數型別轉成 VT_I4。
static HRESULT accessible_child_argument(AccessibleCall *call, UINT index, VARIANT *child) {
    UINT slot = 0;
    VARIANT *source = accessible_argument(call, index, &slot);
    VariantInit(child);
    V_VT(child) = VT_I4;
    V_I4(child) = CHILDID_SELF;
    if (!source || V_VT(source) == VT_EMPTY)
        return S_OK;
    VARIANT *converted;
    const HRESULT status = accessible_convert(call, source, slot, VT_I4, &converted);
    if (SUCCEEDED(status))
        V_I4(child) = V_I4(converted);
    return status;
}

static HRESULT accessible_long_argument(AccessibleCall *call, UINT index, LONG *value) {
    UINT slot = 0;
    VARIANT *source = accessible_argument(call, index, &slot);
    if (!source)
        return DISP_E_PARAMNOTOPTIONAL;
    VARIANT *converted;
    const HRESULT status = accessible_convert(call, source, slot, VT_I4, &converted);
    if (SUCCEEDED(status))
        *value = V_I4(converted);
    return status;
}

// [out] 參數：呼叫端以 VT_BYREF 傳入存放位置；省略時結果丟棄。
static HRESULT accessible_out_long(AccessibleCall *call, UINT index, LONG value) {
    UINT slot = 0;
    VARIANT *target = accessible_argument(call, index, &slot);
    if (!target)
        return S_OK;
    if (V_VT(target) == (VT_BYREF | VT_I4) && V_I4REF(target))
        *V_I4REF(target) = value;
    else if (V_VT(target) == (VT_BYREF | VT_VARIANT) && V_VARIANTREF(target)) {
        VariantClear(V_VARIANTREF(target));
        V_VT(V_VARIANTREF(target)) = VT_I4;
        V_I4(V_VARIANTREF(target)) = value;
    } else
        return accessible_mismatch(call, slot, DISP_E_TYPEMISMATCH);
    return S_OK;
}

static HRESULT accessible_check_out(AccessibleCall *call, UINT index, VARTYPE type) {
    UINT slot = 0;
    VARIANT *target = accessible_argument(call, index, &slot);
    if (!target || V_VT(target) == (VT_BYREF | VT_VARIANT) || V_VT(target) == (VT_BYREF | type))
        return S_OK;
    return accessible_mismatch(call, slot, DISP_E_TYPEMISMATCH);
}

static void accessible_out_string(AccessibleCall *call, UINT index, BSTR value) {
    UINT slot = 0;
    VARIANT *target = accessible_argument(call, index, &slot);
    if (target && V_VT(target) == (VT_BYREF | VT_BSTR) && V_BSTRREF(target)) {
        *V_BSTRREF(target) = value;
        return;
    }
    if (target && V_VT(target) == (VT_BYREF | VT_VARIANT) && V_VARIANTREF(target)) {
        VariantClear(V_VARIANTREF(target));
        V_VT(V_VARIANTREF(target)) = VT_BSTR;
        V_BSTR(V_VARIANTREF(target)) = value;
        return;
    }
    SysFreeString(value);
}

static void accessible_string_result(VARIANT *result, BSTR value) {
    if (value) {
        V_VT(result) = VT_BSTR;
        V_BSTR(result) = value;
    }
}

// 各成員的位置參數上限：(-5000)～(-5018) 依序。
static const BYTE accessible_member_arguments[] = {0, 0, 1, 1, 1, 1, 1, 1, 1, 2, 1, 0, 0, 1, 2, 5, 2, 2, 1};

static HRESULT accessible_invoke(IAccessible *object, DISPID member, REFIID riid, WORD flags, DISPPARAMS *params,
                                 VARIANT *result, UINT *arg_error) {
    if (!IsEqualGUID(riid, &dispatch_null_guid))
        return DISP_E_UNKNOWNINTERFACE;
    if (!params || (params->cArgs && !params->rgvarg) || params->cNamedArgs > params->cArgs ||
        (params->cNamedArgs && !params->rgdispidNamedArgs))
        return E_INVALIDARG;
    if (member > DISPID_ACC_PARENT || member < DISPID_ACC_DODEFAULTACTION)
        return DISP_E_MEMBERNOTFOUND;
    const UINT index = (UINT)(DISPID_ACC_PARENT - member);
    const BOOL put = (flags & (DISPATCH_PROPERTYPUT | DISPATCH_PROPERTYPUTREF)) != 0;
    if (put ? member != DISPID_ACC_NAME && member != DISPID_ACC_VALUE : !(flags & (DISPATCH_METHOD | DISPATCH_PROPERTYGET)))
        return DISP_E_MEMBERNOTFOUND;

    AccessibleCall call = {.params = params, .positional = params->cArgs - params->cNamedArgs, .arg_error = arg_error};
    VARIANT *put_value = NULL;
    UINT put_slot = 0;
    if (put) {
        // 設定值必須是唯一的具名參數 DISPID_PROPERTYPUT（rgvarg[0]）。
        if (params->cNamedArgs != 1 || params->rgdispidNamedArgs[0] != DISPID_PROPERTYPUT)
            return params->cNamedArgs ? DISP_E_PARAMNOTFOUND : DISP_E_PARAMNOTOPTIONAL;
        put_value = &params->rgvarg[0];
        if (V_VT(put_value) == (VT_BYREF | VT_VARIANT) && V_VARIANTREF(put_value))
            put_value = V_VARIANTREF(put_value);
    } else if (params->cNamedArgs)
        return DISP_E_NONAMEDARGS;
    if (call.positional > accessible_member_arguments[index])
        return DISP_E_BADPARAMCOUNT;

    VARIANT local_result;
    VARIANT *out = result ? result : &local_result;
    VariantInit(out);
    const IAccessibleVtbl *methods = object->lpVtbl;
    VARIANT child, *converted = NULL;
    VariantInit(&child);
    LONG first = 0, second = 0, numbers[4] = {0};
    BSTR text = NULL;
    IDispatch *dispatch = NULL;
    HRESULT status = S_OK;

    switch (member) {
    case DISPID_ACC_PARENT:
        status = methods->get_accParent(object, &dispatch);
        break;
    case DISPID_ACC_CHILDCOUNT:
        if (SUCCEEDED(status = methods->get_accChildCount(object, &first))) {
            V_VT(out) = VT_I4;
            V_I4(out) = first;
        }
        break;
    case DISPID_ACC_CHILD:
        if (SUCCEEDED(status = accessible_child_argument(&call, 0, &child)))
            status = methods->get_accChild(object, child, &dispatch);
        break;
    case DISPID_ACC_NAME:
    case DISPID_ACC_VALUE:
        if (FAILED(status = accessible_child_argument(&call, 0, &child)))
            break;
        if (put) {
            if (SUCCEEDED(status = accessible_convert(&call, put_value, put_slot, VT_BSTR, &converted)))
                status = member == DISPID_ACC_NAME ? methods->put_accName(object, child, V_BSTR(converted))
                                                   : methods->put_accValue(object, child, V_BSTR(converted));
            break;
        }
        status = member == DISPID_ACC_NAME ? methods->get_accName(object, child, &text)
                                           : methods->get_accValue(object, child, &text);
        break;
    case DISPID_ACC_DESCRIPTION:
    case DISPID_ACC_HELP:
    case DISPID_ACC_KEYBOARDSHORTCUT:
    case DISPID_ACC_DEFAULTACTION:
        if (FAILED(status = accessible_child_argument(&call, 0, &child)))
            break;
        status = member == DISPID_ACC_DESCRIPTION ? methods->get_accDescription(object, child, &text)
                 : member == DISPID_ACC_HELP      ? methods->get_accHelp(object, child, &text)
                 : member == DISPID_ACC_KEYBOARDSHORTCUT ? methods->get_accKeyboardShortcut(object, child, &text)
                                                        : methods->get_accDefaultAction(object, child, &text);
        break;
    case DISPID_ACC_ROLE:
    case DISPID_ACC_STATE:
        if (SUCCEEDED(status = accessible_child_argument(&call, 0, &child)))
            status = member == DISPID_ACC_ROLE ? methods->get_accRole(object, child, out)
                                               : methods->get_accState(object, child, out);
        break;
    case DISPID_ACC_HELPTOPIC:
        // ([out] BSTR *file, [optional] VARIANT child) → topic。
        if (FAILED(status = accessible_check_out(&call, 0, VT_BSTR)) ||
            FAILED(status = accessible_child_argument(&call, 1, &child)))
            break;
        if (SUCCEEDED(status = methods->get_accHelpTopic(object, &text, child, &first))) {
            accessible_out_string(&call, 0, text);
            text = NULL;
            V_VT(out) = VT_I4;
            V_I4(out) = first;
        }
        break;
    case DISPID_ACC_FOCUS:
        status = methods->get_accFocus(object, out);
        break;
    case DISPID_ACC_SELECTION:
        status = methods->get_accSelection(object, out);
        break;
    case DISPID_ACC_SELECT:
        if (SUCCEEDED(status = accessible_long_argument(&call, 0, &first)) &&
            SUCCEEDED(status = accessible_child_argument(&call, 1, &child)))
            status = methods->accSelect(object, first, child);
        break;
    case DISPID_ACC_LOCATION:
        // ([out] left, top, width, height, [optional] VARIANT child)。
        for (UINT slot = 0; slot < 4 && SUCCEEDED(status); ++slot)
            status = accessible_check_out(&call, slot, VT_I4);
        if (FAILED(status) || FAILED(status = accessible_child_argument(&call, 4, &child)))
            break;
        if (SUCCEEDED(status = methods->accLocation(object, &numbers[0], &numbers[1], &numbers[2], &numbers[3], child)))
            for (UINT slot = 0; slot < 4; ++slot)
                accessible_out_long(&call, slot, numbers[slot]);
        break;
    case DISPID_ACC_NAVIGATE:
        if (SUCCEEDED(status = accessible_long_argument(&call, 0, &first)) &&
            SUCCEEDED(status = accessible_child_argument(&call, 1, &child)))
            status = methods->accNavigate(object, first, child, out);
        break;
    case DISPID_ACC_HITTEST:
        if (SUCCEEDED(status = accessible_long_argument(&call, 0, &first)) &&
            SUCCEEDED(status = accessible_long_argument(&call, 1, &second)))
            status = methods->accHitTest(object, first, second, out);
        break;
    default: // DISPID_ACC_DODEFAULTACTION
        if (SUCCEEDED(status = accessible_child_argument(&call, 0, &child)))
            status = methods->accDoDefaultAction(object, child);
        break;
    }
    if (dispatch) {
        V_VT(out) = VT_DISPATCH;
        V_DISPATCH(out) = dispatch;
    }
    accessible_string_result(out, text);
    for (UINT slot = 0; slot < call.temporaries; ++slot)
        VariantClear(&call.temporary[slot]);
    if (FAILED(status) || !result)
        VariantClear(out);
    return status;
}

// ---- CWnd::XAccessible（m_xAccessible，+0x30） ----

#define ACCESSIBLE_PART_ENTER(field)                                   \
    MfcWindow *window = OLE_OWNER(MfcWindow, part, field);             \
    MfcStateScope scope;                                               \
    MfcMaintainState(&scope, window->module)
#define ACCESSIBLE_PART_LEAVE() MfcRestoreState(&scope)

// CWnd 的介面對應表是空的，外層查不到時本介面仍回應自己的 IID（COM 對稱性）。
static HRESULT accessible_part_query(MfcWindow *window, void *part, REFIID id, void **out, const IID *own,
                                     const IID *alternate) {
    if (!out)
        return E_POINTER;
    HRESULT status = MfcCommandTargetExternalQuery((MfcCommandTarget *)(void *)window, id, out);
    if (FAILED(status) && (IsEqualGUID(id, own) || (alternate && IsEqualGUID(id, alternate)))) {
        *out = part;
        MfcCommandTargetExternalAddRef((MfcCommandTarget *)(void *)window);
        status = S_OK;
    }
    return status;
}

HRESULT STDMETHODCALLTYPE MfcWindowAccessible_QueryInterface(IAccessible *part, REFIID id, void **out) {
    ACCESSIBLE_PART_ENTER(accessible_vtable);
    const HRESULT status = accessible_part_query(window, part, id, out, &accessible_id, &accessible_dispatch_id);
    ACCESSIBLE_PART_LEAVE();
    return status;
}

ULONG STDMETHODCALLTYPE MfcWindowAccessible_AddRef(IAccessible *part) {
    ACCESSIBLE_PART_ENTER(accessible_vtable);
    const ULONG refs = MfcCommandTargetExternalAddRef((MfcCommandTarget *)(void *)window);
    ACCESSIBLE_PART_LEAVE();
    return refs;
}

ULONG STDMETHODCALLTYPE MfcWindowAccessible_Release(IAccessible *part) {
    MfcWindow *window = OLE_OWNER(MfcWindow, part, accessible_vtable);
    MfcStateScope scope;
    MfcMaintainState(&scope, window->module);
    // 最後一次釋放可能刪除視窗物件，模組狀態取自堆疊上的副本，不再讀取 window。
    const ULONG refs = MfcCommandTargetExternalRelease((MfcCommandTarget *)(void *)window);
    MfcRestoreState(&scope);
    return refs;
}

// 這組巢狀介面不帶型別資訊：所有成員都以 GetIDsOfNames／Invoke 的固定 DISPID 存取。
HRESULT STDMETHODCALLTYPE MfcWindowAccessible_GetTypeInfoCount(IAccessible *part, UINT *count) {
    (void)part;
    if (!count)
        return E_POINTER;
    *count = 0;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE MfcWindowAccessible_GetTypeInfo(IAccessible *part, UINT index, LCID locale, ITypeInfo **info) {
    (void)part, (void)index, (void)locale;
    if (!info)
        return E_POINTER;
    *info = NULL;
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE MfcWindowAccessible_GetIDsOfNames(IAccessible *part, REFIID riid, LPOLESTR *names, UINT count,
                                                           LCID locale, DISPID *ids) {
    (void)part, (void)locale;
    return accessible_ids_of_names(riid, names, count, ids);
}

HRESULT STDMETHODCALLTYPE MfcWindowAccessible_Invoke(IAccessible *part, DISPID member, REFIID riid, LCID locale, WORD flags,
                                                    DISPPARAMS *params, VARIANT *result, EXCEPINFO *exception,
                                                    UINT *arg_error) {
    (void)locale, (void)exception;
    ACCESSIBLE_PART_ENTER(accessible_vtable);
    const HRESULT status = accessible_invoke(part, member, riid, flags, params, result, arg_error);
    ACCESSIBLE_PART_LEAVE();
    return status;
}

// 其餘 IAccessible 方法：切換模組狀態後呼叫 CWnd 的可覆寫虛擬函式；衍生類別未提供時退回 CWnd 本身的實作。
#define ACCESSIBLE_PART_METHOD(name, slot, signature, ...)                                           \
    HRESULT STDMETHODCALLTYPE MfcWindowAccessible_##name signature {                                 \
        ACCESSIBLE_PART_ENTER(accessible_vtable);                                                    \
        const HRESULT status = window->vtable->slot ? window->vtable->slot(window, __VA_ARGS__)      \
                                                    : MfcWindow_##name(window, __VA_ARGS__);         \
        ACCESSIBLE_PART_LEAVE();                                                                     \
        return status;                                                                               \
    }

ACCESSIBLE_PART_METHOD(get_accParent, get_acc_parent, (IAccessible *part, IDispatch **parent), parent)
ACCESSIBLE_PART_METHOD(get_accChildCount, get_acc_child_count, (IAccessible *part, LONG *count), count)
ACCESSIBLE_PART_METHOD(get_accChild, get_acc_child, (IAccessible *part, VARIANT child, IDispatch **result), child, result)
ACCESSIBLE_PART_METHOD(get_accName, get_acc_name, (IAccessible *part, VARIANT child, BSTR *name), child, name)
ACCESSIBLE_PART_METHOD(get_accValue, get_acc_value, (IAccessible *part, VARIANT child, BSTR *value), child, value)
ACCESSIBLE_PART_METHOD(get_accDescription, get_acc_description, (IAccessible *part, VARIANT child, BSTR *text), child,
                       text)
ACCESSIBLE_PART_METHOD(get_accRole, get_acc_role, (IAccessible *part, VARIANT child, VARIANT *role), child, role)
ACCESSIBLE_PART_METHOD(get_accState, get_acc_state, (IAccessible *part, VARIANT child, VARIANT *state), child, state)
ACCESSIBLE_PART_METHOD(get_accHelp, get_acc_help, (IAccessible *part, VARIANT child, BSTR *help), child, help)
ACCESSIBLE_PART_METHOD(get_accHelpTopic, get_acc_help_topic, (IAccessible *part, BSTR *file, VARIANT child, LONG *topic),
                       file, child, topic)
ACCESSIBLE_PART_METHOD(get_accKeyboardShortcut, get_acc_keyboard_shortcut,
                       (IAccessible *part, VARIANT child, BSTR *shortcut), child, shortcut)
ACCESSIBLE_PART_METHOD(get_accFocus, get_acc_focus, (IAccessible *part, VARIANT *focus), focus)
ACCESSIBLE_PART_METHOD(get_accSelection, get_acc_selection, (IAccessible *part, VARIANT *selection), selection)
ACCESSIBLE_PART_METHOD(get_accDefaultAction, get_acc_default_action, (IAccessible *part, VARIANT child, BSTR *action),
                       child, action)
ACCESSIBLE_PART_METHOD(accSelect, acc_select, (IAccessible *part, LONG flags, VARIANT child), flags, child)
ACCESSIBLE_PART_METHOD(accLocation, acc_location,
                       (IAccessible *part, LONG *x, LONG *y, LONG *width, LONG *height, VARIANT child), x, y, width,
                       height, child)
ACCESSIBLE_PART_METHOD(accNavigate, acc_navigate, (IAccessible *part, LONG direction, VARIANT start, VARIANT *target),
                       direction, start, target)
ACCESSIBLE_PART_METHOD(accHitTest, acc_hit_test, (IAccessible *part, LONG x, LONG y, VARIANT *child), x, y, child)
ACCESSIBLE_PART_METHOD(accDoDefaultAction, acc_do_default_action, (IAccessible *part, VARIANT child), child)
ACCESSIBLE_PART_METHOD(put_accName, put_acc_name, (IAccessible *part, VARIANT child, BSTR name), child, name)
// CWnd 本身的 put_accValue 與 put_accName 共用同一個實作（見 MFC_WINDOW_BASE_METHODS）。
HRESULT STDMETHODCALLTYPE MfcWindowAccessible_put_accValue(IAccessible *part, VARIANT child, BSTR value) {
    ACCESSIBLE_PART_ENTER(accessible_vtable);
    const HRESULT status = window->vtable->put_acc_value ? window->vtable->put_acc_value(window, child, value)
                                                         : MfcWindow_put_accName(window, child, value);
    ACCESSIBLE_PART_LEAVE();
    return status;
}
#undef ACCESSIBLE_PART_METHOD

// 以標準 IAccessible 槽序排列，代理與其他 COM 用戶端都可直接經由此介面呼叫。
static const IAccessibleVtbl window_accessible_part_vtable = {
    MfcWindowAccessible_QueryInterface,   MfcWindowAccessible_AddRef,
    MfcWindowAccessible_Release,          MfcWindowAccessible_GetTypeInfoCount,
    MfcWindowAccessible_GetTypeInfo,      MfcWindowAccessible_GetIDsOfNames,
    MfcWindowAccessible_Invoke,           MfcWindowAccessible_get_accParent,
    MfcWindowAccessible_get_accChildCount, MfcWindowAccessible_get_accChild,
    MfcWindowAccessible_get_accName,      MfcWindowAccessible_get_accValue,
    MfcWindowAccessible_get_accDescription, MfcWindowAccessible_get_accRole,
    MfcWindowAccessible_get_accState,     MfcWindowAccessible_get_accHelp,
    MfcWindowAccessible_get_accHelpTopic, MfcWindowAccessible_get_accKeyboardShortcut,
    MfcWindowAccessible_get_accFocus,     MfcWindowAccessible_get_accSelection,
    MfcWindowAccessible_get_accDefaultAction, MfcWindowAccessible_accSelect,
    MfcWindowAccessible_accLocation,      MfcWindowAccessible_accNavigate,
    MfcWindowAccessible_accHitTest,       MfcWindowAccessible_accDoDefaultAction,
    MfcWindowAccessible_put_accName,      MfcWindowAccessible_put_accValue,
};

// ---- CWnd::XAccessibleServer（m_xAccessibleServer，+0x34） ----

HRESULT STDMETHODCALLTYPE MfcWindowAccessibleServer_QueryInterface(MfcAccessibleServer *part, REFIID id, void **out) {
    ACCESSIBLE_PART_ENTER(accessible_server_vtable);
    const HRESULT status = accessible_part_query(window, part, id, out, &accessible_server_id, NULL);
    ACCESSIBLE_PART_LEAVE();
    return status;
}

ULONG STDMETHODCALLTYPE MfcWindowAccessibleServer_AddRef(MfcAccessibleServer *part) {
    ACCESSIBLE_PART_ENTER(accessible_server_vtable);
    const ULONG refs = MfcCommandTargetExternalAddRef((MfcCommandTarget *)(void *)window);
    ACCESSIBLE_PART_LEAVE();
    return refs;
}

ULONG STDMETHODCALLTYPE MfcWindowAccessibleServer_Release(MfcAccessibleServer *part) {
    ACCESSIBLE_PART_ENTER(accessible_server_vtable);
    const ULONG refs = MfcCommandTargetExternalRelease((MfcCommandTarget *)(void *)window);
    ACCESSIBLE_PART_LEAVE();
    return refs;
}

HRESULT STDMETHODCALLTYPE MfcWindowAccessibleServer_SetProxy(MfcAccessibleServer *part, MfcAccessibleProxy *proxy) {
    ACCESSIBLE_PART_ENTER(accessible_server_vtable);
    const HRESULT status = window->vtable->set_proxy ? window->vtable->set_proxy(window, proxy)
                                                     : MfcWindowSetProxy(window, proxy);
    ACCESSIBLE_PART_LEAVE();
    return status;
}

HRESULT STDMETHODCALLTYPE MfcWindowAccessibleServer_GetHWND(MfcAccessibleServer *part, HWND *handle) {
    if (!handle)
        return E_POINTER;
    ACCESSIBLE_PART_ENTER(accessible_server_vtable);
    *handle = window->handle;
    ACCESSIBLE_PART_LEAVE();
    return S_OK;
}

// MFC 的伺服器不提供子項列舉；代理與 oleacc 改以 accChildCount／accChild 逐項取得。
HRESULT STDMETHODCALLTYPE MfcWindowAccessibleServer_GetEnumVariant(MfcAccessibleServer *part, IEnumVARIANT **out) {
    (void)part;
    if (!out)
        return E_POINTER;
    *out = NULL;
    return E_NOTIMPL;
}

static const MfcAccessibleServerVtbl window_accessible_server_part_vtable = {
    MfcWindowAccessibleServer_QueryInterface, MfcWindowAccessibleServer_AddRef,
    MfcWindowAccessibleServer_Release,        MfcWindowAccessibleServer_SetProxy,
    MfcWindowAccessibleServer_GetHWND,        MfcWindowAccessibleServer_GetEnumVariant,
};
#undef ACCESSIBLE_PART_ENTER
#undef ACCESSIBLE_PART_LEAVE

// ---- 代理物件：IAccessible／IDispatch、IAccessibleProxy（IUnknown 身分）與 IOleWindow ----

typedef struct AccessibleProxyObject {
    IAccessible accessible;
    MfcAccessibleProxy proxy;
    IOleWindow ole_window;
    LONG refs;
    IAccessible *server_accessible; // CWnd::m_xAccessible（弱參照）
    MfcAccessibleServer *server;    // CWnd::m_xAccessibleServer（弱參照）
} AccessibleProxyObject;

#define PROXY_FROM(part, field) OLE_OWNER(AccessibleProxyObject, part, field)

static HRESULT accessible_proxy_query(AccessibleProxyObject *object, REFIID id, void **out) {
    if (!out)
        return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(id, &mfc_iid_unknown) || IsEqualGUID(id, &accessible_proxy_id))
        *out = &object->proxy;
    else if (IsEqualGUID(id, &accessible_id) || IsEqualGUID(id, &accessible_dispatch_id))
        *out = &object->accessible;
    else if (IsEqualGUID(id, &accessible_ole_window_id))
        *out = &object->ole_window;
    else
        return E_NOINTERFACE;
    InterlockedIncrement(&object->refs);
    return S_OK;
}

static ULONG accessible_proxy_release(AccessibleProxyObject *object) {
    const LONG refs = InterlockedDecrement(&object->refs);
    if (refs == 0) {
        // 代理先消失時通知視窗清掉 m_pProxy，之後的 WM_GETOBJECT 會再建立新的代理。
        MfcAccessibleServer *server = object->server;
        object->server = NULL;
        object->server_accessible = NULL;
        if (server)
            server->lpVtbl->SetProxy(server, NULL);
        MfcOperatorDelete(object);
    }
    return (ULONG)refs;
}

static HRESULT STDMETHODCALLTYPE proxy_query(IAccessible *part, REFIID id, void **out) {
    return accessible_proxy_query(PROXY_FROM(part, accessible), id, out);
}
static ULONG STDMETHODCALLTYPE proxy_add_ref(IAccessible *part) {
    return (ULONG)InterlockedIncrement(&PROXY_FROM(part, accessible)->refs);
}
static ULONG STDMETHODCALLTYPE proxy_release(IAccessible *part) {
    return accessible_proxy_release(PROXY_FROM(part, accessible));
}

static HRESULT STDMETHODCALLTYPE proxy_type_info_count(IAccessible *part, UINT *count) {
    return MfcWindowAccessible_GetTypeInfoCount(part, count);
}
static HRESULT STDMETHODCALLTYPE proxy_type_info(IAccessible *part, UINT index, LCID locale, ITypeInfo **info) {
    return MfcWindowAccessible_GetTypeInfo(part, index, locale, info);
}
static HRESULT STDMETHODCALLTYPE proxy_ids_of_names(IAccessible *part, REFIID riid, LPOLESTR *names, UINT count,
                                                    LCID locale, DISPID *ids) {
    (void)part, (void)locale;
    return accessible_ids_of_names(riid, names, count, ids);
}
// 代理的 Invoke 也經由代理自己的方法，伺服器斷線時一樣回報 RPC_E_DISCONNECTED。
static HRESULT STDMETHODCALLTYPE proxy_invoke(IAccessible *part, DISPID member, REFIID riid, LCID locale, WORD flags,
                                              DISPPARAMS *params, VARIANT *result, EXCEPINFO *exception,
                                              UINT *arg_error) {
    (void)locale, (void)exception;
    return accessible_invoke(part, member, riid, flags, params, result, arg_error);
}

// 轉送：輸出指標為 NULL 時回 E_POINTER，伺服器已切斷時回 RPC_E_DISCONNECTED。
#define PROXY_SERVER(part) IAccessible *server = PROXY_FROM(part, accessible)->server_accessible
#define PROXY_FORWARD(name, signature, output, ...)                                       \
    static HRESULT STDMETHODCALLTYPE proxy_##name signature {                             \
        if (!(output))                                                                    \
            return E_POINTER;                                                             \
        PROXY_SERVER(part);                                                               \
        return server ? server->lpVtbl->name(server, __VA_ARGS__) : RPC_E_DISCONNECTED;   \
    }

PROXY_FORWARD(get_accParent, (IAccessible *part, IDispatch **parent), parent, parent)
PROXY_FORWARD(get_accChildCount, (IAccessible *part, LONG *count), count, count)
PROXY_FORWARD(get_accChild, (IAccessible *part, VARIANT child, IDispatch **result), result, child, result)
PROXY_FORWARD(get_accName, (IAccessible *part, VARIANT child, BSTR *name), name, child, name)
PROXY_FORWARD(get_accValue, (IAccessible *part, VARIANT child, BSTR *value), value, child, value)
PROXY_FORWARD(get_accDescription, (IAccessible *part, VARIANT child, BSTR *text), text, child, text)
PROXY_FORWARD(get_accRole, (IAccessible *part, VARIANT child, VARIANT *role), role, child, role)
PROXY_FORWARD(get_accState, (IAccessible *part, VARIANT child, VARIANT *state), state, child, state)
PROXY_FORWARD(get_accHelp, (IAccessible *part, VARIANT child, BSTR *help), help, child, help)
PROXY_FORWARD(get_accHelpTopic, (IAccessible *part, BSTR *file, VARIANT child, LONG *topic), file && topic, file, child,
              topic)
PROXY_FORWARD(get_accKeyboardShortcut, (IAccessible *part, VARIANT child, BSTR *shortcut), shortcut, child, shortcut)
PROXY_FORWARD(get_accFocus, (IAccessible *part, VARIANT *focus), focus, focus)
PROXY_FORWARD(get_accSelection, (IAccessible *part, VARIANT *selection), selection, selection)
PROXY_FORWARD(get_accDefaultAction, (IAccessible *part, VARIANT child, BSTR *action), action, child, action)
PROXY_FORWARD(accSelect, (IAccessible *part, LONG flags, VARIANT child), TRUE, flags, child)
PROXY_FORWARD(accLocation, (IAccessible *part, LONG *x, LONG *y, LONG *width, LONG *height, VARIANT child),
              x && y && width && height, x, y, width, height, child)
PROXY_FORWARD(accNavigate, (IAccessible *part, LONG direction, VARIANT start, VARIANT *target), target, direction,
              start, target)
PROXY_FORWARD(accHitTest, (IAccessible *part, LONG x, LONG y, VARIANT *child), child, x, y, child)
PROXY_FORWARD(accDoDefaultAction, (IAccessible *part, VARIANT child), TRUE, child)
PROXY_FORWARD(put_accName, (IAccessible *part, VARIANT child, BSTR name), TRUE, child, name)
PROXY_FORWARD(put_accValue, (IAccessible *part, VARIANT child, BSTR value), TRUE, child, value)
#undef PROXY_FORWARD

static const IAccessibleVtbl accessible_proxy_vtable = {
    proxy_query,           proxy_add_ref,        proxy_release,          proxy_type_info_count,
    proxy_type_info,       proxy_ids_of_names,   proxy_invoke,           proxy_get_accParent,
    proxy_get_accChildCount, proxy_get_accChild, proxy_get_accName,      proxy_get_accValue,
    proxy_get_accDescription, proxy_get_accRole, proxy_get_accState,     proxy_get_accHelp,
    proxy_get_accHelpTopic, proxy_get_accKeyboardShortcut, proxy_get_accFocus, proxy_get_accSelection,
    proxy_get_accDefaultAction, proxy_accSelect, proxy_accLocation,      proxy_accNavigate,
    proxy_accHitTest,      proxy_accDoDefaultAction, proxy_put_accName,  proxy_put_accValue,
};

static HRESULT STDMETHODCALLTYPE proxy_part_query(MfcAccessibleProxy *part, REFIID id, void **out) {
    return accessible_proxy_query(PROXY_FROM(part, proxy), id, out);
}
static ULONG STDMETHODCALLTYPE proxy_part_add_ref(MfcAccessibleProxy *part) {
    return (ULONG)InterlockedIncrement(&PROXY_FROM(part, proxy)->refs);
}
static ULONG STDMETHODCALLTYPE proxy_part_release(MfcAccessibleProxy *part) {
    return accessible_proxy_release(PROXY_FROM(part, proxy));
}
// SetServer：保存兩個弱參照；(NULL, NULL) 表示視窗已銷毀。
static HRESULT STDMETHODCALLTYPE proxy_part_set_server(MfcAccessibleProxy *part, IAccessible *accessible,
                                                       MfcAccessibleServer *server) {
    AccessibleProxyObject *object = PROXY_FROM(part, proxy);
    object->server_accessible = accessible;
    object->server = server;
    return S_OK;
}

static const MfcAccessibleProxyVtbl accessible_proxy_part_vtable = {
    proxy_part_query, proxy_part_add_ref, proxy_part_release, proxy_part_set_server,
};

static HRESULT STDMETHODCALLTYPE proxy_window_query(IOleWindow *part, REFIID id, void **out) {
    return accessible_proxy_query(PROXY_FROM(part, ole_window), id, out);
}
static ULONG STDMETHODCALLTYPE proxy_window_add_ref(IOleWindow *part) {
    return (ULONG)InterlockedIncrement(&PROXY_FROM(part, ole_window)->refs);
}
static ULONG STDMETHODCALLTYPE proxy_window_release(IOleWindow *part) {
    return accessible_proxy_release(PROXY_FROM(part, ole_window));
}
// IOleWindow::GetWindow 回報伺服器視窗，供 WindowFromAccessibleObject 由代理找回 HWND。
static HRESULT STDMETHODCALLTYPE proxy_window_get_window(IOleWindow *part, HWND *handle) {
    if (!handle)
        return E_POINTER;
    *handle = NULL;
    MfcAccessibleServer *server = PROXY_FROM(part, ole_window)->server;
    return server ? server->lpVtbl->GetHWND(server, handle) : RPC_E_DISCONNECTED;
}
static HRESULT STDMETHODCALLTYPE proxy_window_context_help(IOleWindow *part, BOOL enter) {
    (void)part, (void)enter;
    return E_NOTIMPL;
}

static const IOleWindowVtbl accessible_proxy_window_vtable = {
    proxy_window_query, proxy_window_add_ref, proxy_window_release, proxy_window_get_window, proxy_window_context_help,
};
#undef PROXY_SERVER
#undef PROXY_FROM

// 建立代理並回傳其 IAccessibleProxy（參考計數 1）。
static HRESULT accessible_proxy_create(MfcAccessibleProxy **out) {
    *out = NULL;
    AccessibleProxyObject *object = MfcOperatorNew(sizeof(*object));
    if (!object)
        return E_OUTOFMEMORY;
    *object = (AccessibleProxyObject){.accessible = {.lpVtbl = (IAccessibleVtbl *)&accessible_proxy_vtable},
                                      .proxy = {.lpVtbl = &accessible_proxy_part_vtable},
                                      .ole_window = {.lpVtbl = (IOleWindowVtbl *)&accessible_proxy_window_vtable},
                                      .refs = 1};
    *out = &object->proxy;
    return S_OK;
}

// ---- CWnd 的代理建立與無視窗子項輔助 ----

// CWnd::SetProxy：只記住代理（弱參照），由代理與 OnDestroy 負責切斷。
HRESULT __attribute__((thiscall)) MfcWindowSetProxy(MfcWindow *window, void *proxy) {
    window->accessible_proxy = proxy;
    return S_OK;
}

// CWnd::CreateAccessibleProxy：只回應 OBJID_CLIENT；先確保標準物件存在，再沿用或建立代理並交給 LresultFromObject。
HRESULT __attribute__((thiscall)) MfcWindowCreateAccessibleProxy(MfcWindow *window, WPARAM wparam, LPARAM lparam,
                                                                 LRESULT *result) {
    if ((LONG)lparam != OBJID_CLIENT)
        return E_FAIL;
    if (!result)
        return E_POINTER;
    HRESULT status = window->vtable->ensure_standard_object ? window->vtable->ensure_standard_object(window)
                                                            : MfcWindowEnsureStdObj(window);
    if (FAILED(status))
        return status;
    MfcAccessibleProxy *proxy = window->accessible_proxy;
    if (proxy) {
        *result = LresultFromObject(&accessible_id, wparam, (IUnknown *)proxy);
        return S_OK;
    }
    if (FAILED(status = accessible_proxy_create(&proxy)))
        return status;
    window->accessible_proxy = proxy;
    proxy->lpVtbl->SetServer(proxy, (IAccessible *)(void *)&window->accessible_vtable,
                             (MfcAccessibleServer *)(void *)&window->accessible_server_vtable);
    *result = LresultFromObject(&accessible_id, wparam, (IUnknown *)proxy);
    // LresultFromObject 自行保留交付用的參考；建立時的參考在此放掉，代理之後由用戶端持有。
    proxy->lpVtbl->Release(proxy);
    return S_OK;
}

// 容器清單中無視窗控制項的站台，依清單順序。
static MfcOleControlSite *accessible_windowless_site(MfcListNode *node) {
    const MfcControlSiteOrWnd *entry = node->data;
    return entry && entry->site && entry->site->windowless ? entry->site : NULL;
}

LONG __attribute__((thiscall)) MfcWindowGetWindowLessChildCount(MfcWindow *window) {
    LONG count = 0;
    if (window->control_container)
        for (MfcListNode *node = container_list(window->control_container)->head; node; node = node->next)
            count += accessible_windowless_site(node) != NULL;
    return count;
}

LONG __attribute__((thiscall)) MfcWindowGetWindowedChildCount(MfcWindow *window) {
    LONG count = 0;
    for (HWND child = window->handle ? GetWindow(window->handle, GW_CHILD) : NULL; child;
         child = GetWindow(child, GW_HWNDNEXT))
        ++count;
    return count;
}

// 子項編號：1～N 是子視窗（依 Z 順序），其後接容器中的無視窗控制項。
LONG __attribute__((thiscall)) MfcWindowGetAccessibleChildCount(MfcWindow *window) {
    return MfcWindowGetWindowLessChildCount(window) + MfcWindowGetWindowedChildCount(window);
}

// 子視窗回傳其 OBJID_WINDOW 物件；無視窗控制項是簡單元素，回 S_FALSE。
HRESULT __attribute__((thiscall)) MfcWindowGetAccessibleChild(MfcWindow *window, VARIANT child, IDispatch **result) {
    if (!result)
        return E_POINTER;
    *result = NULL;
    if (V_VT(&child) != VT_I4 || V_I4(&child) < 1)
        return E_INVALIDARG;
    LONG index = V_I4(&child);
    for (HWND item = window->handle ? GetWindow(window->handle, GW_CHILD) : NULL; item; item = GetWindow(item, GW_HWNDNEXT))
        if (--index == 0)
            return AccessibleObjectFromWindow(item, (DWORD)OBJID_WINDOW, &accessible_id, (void **)result);
    return S_FALSE;
}

static HRESULT accessible_name_from_string(MfcString *text, BSTR *name) {
    *name = SysAllocStringLen(text->characters, (UINT)MfcStringGetLength(text));
    MfcStringDestroy(text);
    return *name ? S_OK : E_OUTOFMEMORY;
}

// CHILDID_SELF 是視窗（或其站台）的文字；無視窗控制項取站台的文字；子視窗交給標準物件，這裡回 E_INVALIDARG。
HRESULT __attribute__((thiscall)) MfcWindowGetAccessibleName(MfcWindow *window, VARIANT child, BSTR *name) {
    if (!name)
        return E_POINTER;
    *name = NULL;
    if (V_VT(&child) != VT_I4)
        return E_INVALIDARG;
    MfcString text;
    if (V_I4(&child) == CHILDID_SELF) {
        if (!window->control_site && !IsWindow(window->handle))
            return E_FAIL;
        MfcStringInit(&text);
        MfcWindowGetWindowTextString(window, &text);
        return accessible_name_from_string(&text, name);
    }
    LONG count = MfcWindowGetWindowedChildCount(window);
    if (V_I4(&child) <= count || !window->control_container)
        return E_INVALIDARG;
    for (MfcListNode *node = container_list(window->control_container)->head; node; node = node->next) {
        MfcOleControlSite *site = accessible_windowless_site(node);
        if (site && ++count == V_I4(&child)) {
            MfcStringInit(&text);
            site_methods(site)->get_window_text(site, &text);
            return accessible_name_from_string(&text, name);
        }
    }
    return E_INVALIDARG;
}

// 螢幕座標落在無視窗控制項的矩形內就回報該子項編號；否則交給標準物件。
HRESULT __attribute__((thiscall)) MfcWindowGetAccessibilityHitTest(MfcWindow *window, LONG x, LONG y, VARIANT *child) {
    if (!child)
        return E_POINTER;
    if (window->control_container) {
        POINT point = {x, y};
        ScreenToClient(window->handle, &point);
        LONG count = MfcWindowGetWindowedChildCount(window);
        for (MfcListNode *node = container_list(window->control_container)->head; node; node = node->next) {
            MfcOleControlSite *site = accessible_windowless_site(node);
            if (!site)
                continue;
            ++count;
            if (PtInRect(&site->rect, point)) {
                VariantInit(child);
                V_VT(child) = VT_I4;
                V_I4(child) = count;
                return S_OK;
            }
        }
    }
    return MfcWindow_accHitTest(window, x, y, child);
}

// 標準物件回報不了的子項（無視窗控制項）改用站台矩形，換成螢幕座標回報。
HRESULT __attribute__((thiscall)) MfcWindowGetAccessibilityLocation(MfcWindow *window, VARIANT child, LONG *x, LONG *y,
                                                                    LONG *width, LONG *height) {
    HRESULT status = MfcWindow_accLocation(window, x, y, width, height, child);
    if (SUCCEEDED(status) || !window->control_container || V_VT(&child) != VT_I4 || !x || !y || !width || !height)
        return status;
    LONG count = 0;
    if (FAILED(MfcWindow_get_accChildCount(window, &count)))
        return status;
    if (V_I4(&child) <= count || V_I4(&child) > count + MfcWindowGetWindowLessChildCount(window))
        return status;
    for (MfcListNode *node = container_list(window->control_container)->head; node; node = node->next) {
        MfcOleControlSite *site = accessible_windowless_site(node);
        if (!site || ++count != V_I4(&child))
            continue;
        RECT bounds = site->rect;
        ClientToScreen(window->handle, (POINT *)&bounds.left);
        ClientToScreen(window->handle, (POINT *)&bounds.right);
        *x = bounds.left;
        *y = bounds.top;
        *width = bounds.right - bounds.left;
        *height = bounds.bottom - bounds.top;
        return S_OK;
    }
    return status;
}
