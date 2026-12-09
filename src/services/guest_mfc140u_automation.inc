// MFC 自動化核心（x86 MFC 14 版面）：CCmdTarget 的派送表查詢、引數堆疊組裝與成員函式呼叫、標準屬性存取、
// 控制項事件接收（OnEvent）與 OLE 動詞，COleDispatchImpl（CCmdTarget 的 IDispatch 部件）、COleDispatchDriver
// （用戶端包裝）、COleDispatchException 與 CEnumOleVerb。引數轉型、BSTR 與介面生命週期交給 oleaut32，
// 派送表的成員函式經 thiscall 跳板呼叫。

enum {
    dispatch_vt_alias = 0xfff,       // 預設值別名項目（DISP_DEFVALUE 產生的 VT_MFCVALUE）
    dispatch_param_named = 0xff,     // 參數字串中具名引數（DISPID_PROPERTYPUT）的分隔位元組
    dispatch_param_byref = 0x40,     // 參數字串中的傳址旗標
    dispatch_vt_limit = 0x16,        // 參數字串可用的 VARTYPE 上限（VT_UI8 之後）
    dispatch_stack_reserve = 16,     // 堆疊引數區保留的額外空間
    dispatch_local_temps = 8,
    dispatch_local_stack = 256,
    dispatch_help_base = 0x60000,    // 派送例外的說明內容編號基底
    dispatch_not_supported_get = 0xf18c,
    dispatch_not_supported_set = 0xf18d,
    dispatch_error_generic = 0xf108,
    dispatch_error_memory = 0xf10a,
    dispatch_message_buffer = 256,
    ole_verb_message = 0xc002,       // 訊息表中的 OLE 動詞項目
    ole_verb_named_id = 1,           // ON_OLEVERB 具名動詞的項目編號
    ole_verb_grow = 10,
};

static const GUID dispatch_null_guid;
static const DISPID dispatch_put_id = DISPID_PROPERTYPUT;

static const MfcDispatchMap *dispatch_map_of(const MfcCommandTarget *target) {
    return target->vtable->dispatch_map ? target->vtable->dispatch_map(target) : MfcCommandTargetThisDispatchMap();
}

static const MfcDispatchMap *dispatch_map_base(const MfcDispatchMap *map) { return map->base ? map->base() : NULL; }

static BOOL dispatch_invoke_allowed(const MfcCommandTarget *target, DISPID id) {
    return target->vtable->is_invoke_allowed ? target->vtable->is_invoke_allowed(target, id) : TRUE;
}

static BOOL dispatch_interface_id(const MfcCommandTarget *target, GUID *id) {
    return target->vtable->get_dispatch_iid ? target->vtable->get_dispatch_iid(target, id) : FALSE;
}

void WINAPI AfxVariantInit(VARIANT *variant) { memset(variant, 0, sizeof(*variant)); }

// BSTR 依 SysStringLen 的長度整段複製，內嵌的 NUL 一併保留。
void WINAPI AfxBSTR2CString(MfcString *string, BSTR text) {
    if (!string)
        return;
    MfcStringSetStringNW(string, text ? text : L"", (int)SysStringLen(text));
}

// ---- thiscall 跳板 ----

// arguments[0] 是 this（放入 ECX），其餘依序複製到對齊後的堆疊，由被呼叫端依自身參數清除；
// 返回後以框架指標還原堆疊，整數結果留在 EDX:EAX，浮點結果留在 ST0。
__asm__(".text\n"
        ".p2align 4\n"
        "_mfc_dispatch_call:\n"
        "\tpushl %ebp\n"
        "\tmovl %esp, %ebp\n"
        "\tpushl %esi\n"
        "\tpushl %edi\n"
        "\tmovl 12(%ebp), %esi\n"
        "\tmovl 16(%ebp), %ecx\n"
        "\tsubl %ecx, %esp\n"
        "\tandl $-16, %esp\n"
        "\tmovl %esp, %edi\n"
        "\tcld\n"
        "\trep movsb\n"
        "\tmovl 8(%ebp), %eax\n"
        "\tpopl %ecx\n"
        "\tcall *%eax\n"
        "\tleal -8(%ebp), %esp\n"
        "\tpopl %edi\n"
        "\tpopl %esi\n"
        "\tpopl %ebp\n"
        "\tret\n");
UINT64 __cdecl mfc_dispatch_call(const void *function, const void *arguments, size_t size) __asm__("_mfc_dispatch_call");
double __cdecl mfc_dispatch_call_double(const void *function, const void *arguments, size_t size)
    __asm__("_mfc_dispatch_call");
float __cdecl mfc_dispatch_call_float(const void *function, const void *arguments, size_t size)
    __asm__("_mfc_dispatch_call");

// ---- CVariantBoolConverter ----

// 傳址 BOOL 與 VARIANT_BOOL 的對應；owned 的 BOOL 由轉換器配置並在結束時釋放。
typedef struct MfcVariantBoolPair {
    BOOL *value;
    VARIANT_BOOL *variant;
    BOOL owned;
} MfcVariantBoolPair;

// CArray 版面；轉換器只在 MFC 內部以區域物件建立，不經虛擬函式使用。
typedef struct MfcVariantBoolConverter {
    const void *vtable;
    MfcVariantBoolPair *pairs;
    INT_PTR count, capacity, growth;
} MfcVariantBoolConverter;

_Static_assert(sizeof(MfcVariantBoolPair) == 12 && sizeof(MfcVariantBoolConverter) == 20, "x86 CVariantBoolConverter");

static void bool_converter_add(MfcVariantBoolConverter *converter, BOOL *value, VARIANT_BOOL *variant, BOOL owned) {
    if (converter->count == converter->capacity) {
        const INT_PTR capacity = converter->capacity + (converter->growth > 0 ? converter->growth : 4);
        MfcVariantBoolPair *grown = capacity > 0 && (size_t)capacity <= SIZE_MAX / sizeof(*grown)
            ? MfcOperatorNew((size_t)capacity * sizeof(*grown)) : NULL;
        if (!grown) {
            if (owned)
                MfcOperatorDelete(value);
            AfxThrowMemoryException();
        }
        if (converter->count)
            memcpy(grown, converter->pairs, (size_t)converter->count * sizeof(*grown));
        MfcOperatorDelete(converter->pairs);
        converter->pairs = grown;
        converter->capacity = capacity;
    }
    converter->pairs[converter->count++] = (MfcVariantBoolPair){value, variant, owned};
}

static void bool_converter_to_variants(const MfcVariantBoolConverter *converter) {
    for (INT_PTR index = 0; index < converter->count; ++index) {
        const MfcVariantBoolPair *pair = &converter->pairs[index];
        *pair->variant = *pair->value ? VARIANT_TRUE : VARIANT_FALSE;
    }
}

static void bool_converter_to_bools(const MfcVariantBoolConverter *converter) {
    for (INT_PTR index = 0; index < converter->count; ++index) {
        const MfcVariantBoolPair *pair = &converter->pairs[index];
        *pair->value = *pair->variant != VARIANT_FALSE;
    }
}

static void bool_converter_destroy(MfcVariantBoolConverter *converter) {
    for (INT_PTR index = 0; index < converter->count; ++index) {
        if (converter->pairs[index].owned)
            MfcOperatorDelete(converter->pairs[index].value);
    }
    MfcOperatorDelete(converter->pairs);
    converter->pairs = NULL;
    converter->count = converter->capacity = 0;
}

// ---- COleDispatchException ----

typedef struct MfcOleDispatchException {
    MfcException base;
    WORD code;
    MfcString description;
    DWORD help_context;
    MfcString help_file;
    MfcString source;
    HRESULT error;
} MfcOleDispatchException;

_Static_assert(sizeof(MfcOleDispatchException) == 32 && offsetof(MfcOleDispatchException, code) == 8 &&
               offsetof(MfcOleDispatchException, description) == 12 &&
               offsetof(MfcOleDispatchException, help_context) == 16 &&
               offsetof(MfcOleDispatchException, help_file) == 20 && offsetof(MfcOleDispatchException, source) == 24 &&
               offsetof(MfcOleDispatchException, error) == 28,
               "x86 COleDispatchException");

static const MfcExceptionVtable dispatch_exception_vtable;

static void dispatch_set_text(MfcString *string, const WCHAR *text) { MfcStringSetStringW(string, text ? text : L""); }

MfcOleDispatchException *MFC_THISCALL MfcOleDispatchExceptionConstruct(MfcOleDispatchException *exception,
                                                                     const WCHAR *description, UINT help_id,
                                                                     WORD code) {
    exception->base.vtable = &dispatch_exception_vtable;
    exception->base.auto_delete = TRUE;
    MfcStringInit(&exception->description);
    MfcStringInit(&exception->help_file);
    MfcStringInit(&exception->source);
    exception->code = code;
    exception->help_context = help_id ? help_id + dispatch_help_base : 0;
    exception->error = code ? S_OK : E_UNEXPECTED;
    dispatch_set_text(&exception->description, description);
    return exception;
}

void MFC_THISCALL MfcOleDispatchExceptionDestruct(MfcOleDispatchException *exception) {
    exception->base.vtable = &dispatch_exception_vtable;
    MfcStringDestroy(&exception->source);
    MfcStringDestroy(&exception->help_file);
    MfcStringDestroy(&exception->description);
}

static MfcException *MFC_THISCALL dispatch_exception_delete(MfcException *exception, UINT flags) {
    return object_delete(exception, flags, (MfcObjectDestructor)MfcOleDispatchExceptionDestruct,
                         sizeof(MfcOleDispatchException));
}

static const MfcRuntimeClass *MFC_THISCALL dispatch_exception_class(const MfcException *exception) {
    (void)exception;
    return &mfc_class_COleDispatchException;
}

// 錯誤訊息即例外描述（截斷到緩衝區），沒有說明內容編號。
BOOL MFC_THISCALL MfcOleDispatchExceptionGetErrorMessage(const MfcException *instance, WCHAR *buffer, UINT size,
                                                        UINT *help) {
    if (help)
        *help = 0;
    if (buffer && size)
        lstrcpynW(buffer, ((const MfcOleDispatchException *)instance)->description.characters, (int)size);
    return TRUE;
}

// 非 const 版本的 GetErrorMessage 轉給 const 版本。
static BOOL MFC_THISCALL dispatch_exception_message(const MfcException *exception, WCHAR *buffer, UINT size,
                                                   UINT *help) {
    return exception->vtable->get_message_const(exception, buffer, size, help);
}

static const MfcExceptionVtable dispatch_exception_vtable = {
    dispatch_exception_class, dispatch_exception_delete, exception_serialize, exception_assert_valid, exception_dump,
    dispatch_exception_message, MfcOleDispatchExceptionGetErrorMessage, MfcExceptionReportError,
};

static const MfcThrowTypeDescriptor dispatch_exception_desc = {.name = ".PAVCOleDispatchException@@"};
static const MfcCatchableType dispatch_exception_type = {1, &dispatch_exception_desc, 0, -1, 0, sizeof(void *), NULL};
static const MfcCatchableTypes dispatch_exception_types = {
    4, {&dispatch_exception_type, &exception_type, &object_type, &pointer_type}};
static const MfcThrowInfo dispatch_exception_throw = {.types = &dispatch_exception_types};

static void __attribute__((noreturn)) dispatch_throw(MfcOleDispatchException *exception) {
    _CxxThrowException(&exception, &dispatch_exception_throw);
}

void WINAPI __attribute__((noreturn)) MfcAfxThrowOleDispatchExceptionText(WORD code, const WCHAR *description,
                                                                         UINT help_id) {
    MfcOleDispatchException *exception = mfc_allocate(sizeof(*exception));
    dispatch_throw(MfcOleDispatchExceptionConstruct(exception, description, help_id, code));
}

// 描述從資源字串載入；說明編號為 -1 時沿用描述的資源編號。
void WINAPI __attribute__((noreturn)) MfcAfxThrowOleDispatchExceptionId(WORD code, UINT description_id,
                                                                       UINT help_id) {
    WCHAR description[dispatch_message_buffer];
    description[0] = 0;
    AfxLoadStringW(description_id, description, ARRAYSIZE(description));
    MfcAfxThrowOleDispatchExceptionText(code, description, help_id == UINT_MAX ? description_id : help_id);
}

// 把 CATCH_ALL 攔到的例外填入 EXCEPINFO：派送例外帶出代碼、描述、來源與說明檔，其他例外以通用訊息描述；
// 未指定來源時用應用程式名稱，有說明編號而無說明檔時用應用程式的說明路徑。
void WINAPI MfcOleDispatchExceptionProcess(EXCEPINFO *info, const MfcException *exception) {
    memset(info, 0, sizeof(*info));
    WCHAR text[dispatch_message_buffer];
    const WCHAR *description = text;
    text[0] = 0;
    if (MfcObjectIsKindOf(exception, &mfc_class_COleDispatchException)) {
        const MfcOleDispatchException *dispatch = (const MfcOleDispatchException *)exception;
        description = dispatch->description.characters;
        info->wCode = dispatch->code;
        info->dwHelpContext = dispatch->help_context;
        info->scode = dispatch->error;
        if (!MfcStringIsEmpty(&dispatch->help_file))
            info->bstrHelpFile = SysAllocString(dispatch->help_file.characters);
        if (!MfcStringIsEmpty(&dispatch->source))
            info->bstrSource = SysAllocString(dispatch->source.characters);
    } else {
        const UINT id = MfcObjectIsKindOf(exception, &mfc_class_CMemoryException) ? dispatch_error_memory
                                                                                  : dispatch_error_generic;
        AfxLoadStringW(id, text, ARRAYSIZE(text));
        info->wCode = (WORD)id;
    }
    info->bstrDescription = SysAllocString(description);
    MfcModuleState *module = AfxGetModuleState();
    if (!info->bstrSource) {
        MfcString converted = {0};
        const WCHAR *source = mfc_app_text_to_wide(&converted, module->application_name);
        info->bstrSource = SysAllocString(source ? source : L"");
        mfc_app_text_release(&converted);
    }
    if (!info->bstrHelpFile && info->dwHelpContext) {
        const MfcWinApp *app = (const MfcWinApp *)module->application;
        if (app) {
            MfcString converted = {0};
            const WCHAR *path = mfc_app_text_to_wide(&converted, app->help_path);
            info->bstrHelpFile = SysAllocString(path ? path : L"");
            mfc_app_text_release(&converted);
        }
    }
}

// ---- 派送表查詢 ----

UINT WINAPI MfcCommandTargetGetEntryCount(const MfcDispatchMap *map) {
    if (*map->entry_count == UINT_MAX) {
        UINT count = 0;
        for (const MfcDispatchEntry *entry = map->entries; entry->offset != -1; ++entry)
            ++count;
        *map->entry_count = count;
    }
    return *map->entry_count;
}

// 名稱比對不分大小寫；項目沒有指定 DISPID 時以（索引＋1，繼承深度）組成成員編號。
LONG WINAPI MfcCommandTargetMemberIDFromName(const MfcDispatchMap *map, const WCHAR *name) {
    for (WORD depth = 0; map; map = dispatch_map_base(map), ++depth) {
        const UINT count = MfcCommandTargetGetEntryCount(map);
        for (UINT index = 0; index < count; ++index) {
            const MfcDispatchEntry *entry = &map->entries[index];
            if (entry->type == dispatch_vt_alias || !entry->name || !name)
                continue;
            if (CompareStringW(LOCALE_INVARIANT, NORM_IGNORECASE, entry->name, -1, name, -1) == CSTR_EQUAL)
                return entry->id != DISPID_UNKNOWN ? entry->id : (LONG)MAKELONG(index + 1, depth);
        }
    }
    return DISPID_UNKNOWN;
}

static const MfcDispatchEntry *dispatch_find_id(const MfcDispatchMap *map, LONG id) {
    for (; map; map = dispatch_map_base(map)) {
        for (const MfcDispatchEntry *entry = map->entries; entry->offset != -1; ++entry) {
            if (entry->id == id)
                return entry;
        }
    }
    return NULL;
}

// DISPID_VALUE 先轉成別名項目指向的成員；正的成員編號依（索引，深度）直接定位，其餘逐項比對 DISPID。
const MfcDispatchEntry *WINAPI MfcCommandTargetGetDispEntry(MfcCommandTarget *target, LONG id) {
    const MfcDispatchMap *top = dispatch_map_of(target);
    if (id == DISPID_VALUE) {
        const MfcDispatchEntry *alias = NULL;
        for (const MfcDispatchMap *map = top; map && !alias; map = dispatch_map_base(map)) {
            for (const MfcDispatchEntry *entry = map->entries; entry->offset != -1; ++entry) {
                if (entry->type == dispatch_vt_alias) {
                    alias = entry;
                    break;
                }
            }
        }
        if (alias) {
            id = alias->id;
            if (id == DISPID_UNKNOWN) {
                id = MfcCommandTargetMemberIDFromName(top, alias->name);
                if (id == DISPID_UNKNOWN)
                    return NULL;
            }
        }
    }
    if (id > 0) {
        const MfcDispatchMap *map = top;
        for (UINT depth = 0; map && depth < HIWORD(id); ++depth)
            map = dispatch_map_base(map);
        if (map) {
            const UINT index = LOWORD(id);
            if (index && index <= MfcCommandTargetGetEntryCount(map)) {
                const MfcDispatchEntry *entry = &map->entries[index - 1];
                if (entry->id == DISPID_UNKNOWN || entry->id == id)
                    return entry;
            }
        }
    }
    return dispatch_find_id(top, id);
}

// ---- 引數堆疊 ----

static const BYTE dispatch_result_size[dispatch_vt_limit] = {[VT_CY] = 4, [VT_VARIANT] = 4};
static const BYTE dispatch_byref_size[dispatch_vt_limit] = {0, 0, 4, 4, 4, 4, 4, 4, 4, 4, 4,
                                                            4, 4, 4, 4, 0, 4, 4, 4, 4, 4, 4};
static const BYTE dispatch_byvalue_size[dispatch_vt_limit] = {0, 0, 4, 4, 4, 8, 8, 8, 4, 4, 4,
                                                              4, 4, 4, 4, 0, 4, 4, 4, 4, 8, 8};

// this、結構回傳值的隱藏指標與各參數所需的堆疊位元組；VT_UI8 之後的型別不合法。
UINT WINAPI MfcCommandTargetGetStackSize(const BYTE *params, VARTYPE result) {
    if (result >= dispatch_vt_limit)
        AfxThrowInvalidArgException();
    UINT size = sizeof(void *) + dispatch_result_size[result];
    for (; params && *params; ++params) {
        if (*params == dispatch_param_named)
            continue;
        const BYTE type = *params & (BYTE)~dispatch_param_byref;
        if (type >= dispatch_vt_limit)
            AfxThrowInvalidArgException();
        size += ((*params & dispatch_param_byref) ? dispatch_byref_size : dispatch_byvalue_size)[type];
    }
    return size;
}

static BYTE *dispatch_push_value(BYTE *at, VARTYPE type, const VARIANT *argument) {
    switch (type) {
    case VT_I2: *(LONG *)(void *)at = argument->iVal; break;
    case VT_UI2: *(ULONG *)(void *)at = argument->uiVal; break;
    case VT_I1: *(LONG *)(void *)at = (signed char)argument->cVal; break;
    case VT_UI1: *(ULONG *)(void *)at = argument->bVal; break;
    case VT_R4: *(float *)(void *)at = argument->fltVal; break;
    case VT_R8:
    case VT_DATE: memcpy(at, &argument->dblVal, sizeof(double)); return at + 8;
    case VT_CY:
    case VT_I8:
    case VT_UI8: memcpy(at, &argument->llVal, sizeof(LONGLONG)); return at + 8;
    case VT_BOOL: *(LONG *)(void *)at = argument->boolVal != VARIANT_FALSE; break;
    case VT_VARIANT: *(const VARIANT **)(void *)at = argument; break;
    case VT_I4:
    case VT_BSTR:
    case VT_DISPATCH:
    case VT_ERROR:
    case VT_UNKNOWN:
    case VT_UI4: *(LONG *)(void *)at = argument->lVal; break;
    default: return at;
    }
    return at + 4;
}

static VARIANT dispatch_missing_argument;

// 依參數字串把 DISPPARAMS（反序）轉成 thiscall 堆疊。型別不符的引數先轉入暫存 VARIANT；具名的 PROPERTYPUT
// 值在 0xFF 分隔後取用；省略的選用 VARIANT 參數以 DISP_E_PARAMNOTFOUND 的錯誤值補上。
HRESULT MFC_THISCALL MfcCommandTargetPushStackArgs(MfcCommandTarget *target, BYTE *stack, const BYTE *params,
                                                  void *result, VARTYPE result_type, DISPPARAMS *dp, UINT *arg_error,
                                                  VARIANT *temps, MfcVariantBoolConverter *converter) {
    BYTE *at = stack;
    *(void **)(void *)at = target;
    at += sizeof(void *);
    if (result_type == VT_CY || result_type == VT_VARIANT) {
        *(void **)(void *)at = result;
        at += sizeof(void *);
    }
    int index = (int)dp->cArgs;
    int named = (int)dp->cNamedArgs;
    BOOL after_named = FALSE;
    for (; *params; ++params) {
        VARTYPE type = *params;
        --index;
        if (type != dispatch_param_named && (type & dispatch_param_byref))
            type = (VARTYPE)((type & ~dispatch_param_byref) | VT_BYREF);
        const VARIANT *argument;
        if (index >= named) {
            if (type == dispatch_param_named)
                break;
            argument = &dp->rgvarg[index];
            if (type != VT_VARIANT && type != argument->vt) {
                const HRESULT converted = VariantChangeType(&temps[index], (VARIANT *)argument, 0, type);
                if (FAILED(converted)) {
                    *arg_error = (UINT)index;
                    return converted;
                }
                argument = &temps[index];
            }
            if (type & VT_BYREF) {
                void *pointer = argument->byref;
                if (type == (VT_BOOL | VT_BYREF) && converter) {
                    if (!argument->pboolVal)
                        AfxThrowInvalidArgException();
                    BOOL *value = mfc_allocate(sizeof(BOOL));
                    *value = *argument->pboolVal != VARIANT_FALSE;
                    bool_converter_add(converter, value, argument->pboolVal, TRUE);
                    pointer = value;
                }
                *(void **)(void *)at = pointer;
                at += sizeof(void *);
                continue;
            }
        } else {
            if (type == dispatch_param_named) {
                index = (int)dp->cNamedArgs;
                named = 0;
                after_named = TRUE;
                continue;
            }
            if (after_named || type != VT_VARIANT)
                break;
            dispatch_missing_argument.vt = VT_ERROR;
            dispatch_missing_argument.scode = DISP_E_PARAMNOTFOUND;
            argument = &dispatch_missing_argument;
        }
        at = dispatch_push_value(at, type, argument);
    }
    if (index > 0) {
        *arg_error = (UINT)index;
        return DISP_E_BADPARAMCOUNT;
    }
    if (*params) {
        *arg_error = dp->cArgs;
        return DISP_E_PARAMNOTOPTIONAL;
    }
    return S_OK;
}

// ---- 成員函式呼叫 ----

typedef union DispatchValue {
    VARIANT variant;
    LONGLONG wide;
    double real;
    float single;
    DWORD word;
} DispatchValue;

typedef struct DispatchCall {
    MfcCommandTarget *target;
    const void *function;
    const BYTE *params;
    VARTYPE result_type;
    DISPPARAMS *dp;
    UINT *arg_error;
    VARIANT *temps;
    BYTE *stack;
    UINT stack_size;
    HRESULT result;
    MfcVariantBoolConverter converter;
    DispatchValue value;
    VARIANT local_temps[dispatch_local_temps];
    BYTE local_stack[dispatch_local_stack];
} DispatchCall;

static void dispatch_call_body(void *context) {
    DispatchCall *call = context;
    const UINT count = call->dp->cArgs;
    if (count) {
        if (count > dispatch_local_temps) {
            if (count > UINT_MAX / sizeof(VARIANT))
                AfxThrowMemoryException();
            call->temps = mfc_allocate((size_t)count * sizeof(VARIANT));
        } else {
            call->temps = call->local_temps;
        }
        memset(call->temps, 0, (size_t)count * sizeof(VARIANT));
    }
    call->stack_size = MfcCommandTargetGetStackSize(call->params, call->result_type) + dispatch_stack_reserve;
    call->stack = call->stack_size <= sizeof(call->local_stack) ? call->local_stack : mfc_allocate(call->stack_size);
    call->result = MfcCommandTargetPushStackArgs(call->target, call->stack, call->params, &call->value,
                                                 call->result_type, call->dp, call->arg_error, call->temps,
                                                 &call->converter);
    if (FAILED(call->result))
        return;
    switch (call->result_type) {
    case VT_R4: call->value.single = mfc_dispatch_call_float(call->function, call->stack, call->stack_size); break;
    case VT_R8:
    case VT_DATE: call->value.real = mfc_dispatch_call_double(call->function, call->stack, call->stack_size); break;
    case VT_CY:
    case VT_VARIANT: mfc_dispatch_call(call->function, call->stack, call->stack_size); break;
    default: call->value.wide = (LONGLONG)mfc_dispatch_call(call->function, call->stack, call->stack_size); break;
    }
}

static void dispatch_call_release(DispatchCall *call) {
    if (call->temps) {
        for (UINT index = 0; index < call->dp->cArgs; ++index)
            VariantClear(&call->temps[index]);
        if (call->temps != call->local_temps)
            MfcOperatorDelete(call->temps);
        call->temps = NULL;
    }
    if (call->stack && call->stack != call->local_stack)
        MfcOperatorDelete(call->stack);
    call->stack = NULL;
    bool_converter_destroy(&call->converter);
}

static void dispatch_store_result(VARIANT *result, VARTYPE type, DispatchValue *value) {
    if (result) {
        result->vt = type;
        switch (type) {
        case VT_I2:
        case VT_UI2: result->iVal = (SHORT)value->word; break;
        case VT_I4:
        case VT_BSTR:
        case VT_DISPATCH:
        case VT_ERROR:
        case VT_UNKNOWN:
        case VT_UI4: result->lVal = (LONG)value->word; break;
        case VT_R4: result->fltVal = value->single; break;
        case VT_R8:
        case VT_DATE: result->dblVal = value->real; break;
        case VT_CY:
        case VT_I8:
        case VT_UI8: result->llVal = value->wide; break;
        case VT_BOOL: result->boolVal = (WORD)value->word ? VARIANT_TRUE : VARIANT_FALSE; break;
        case VT_VARIANT: *result = value->variant; break;
        case VT_I1:
        case VT_UI1: result->bVal = (BYTE)value->word; break;
        default: break;
        }
        return;
    }
    // 呼叫端不要結果：釋放成員函式交出的資源。
    switch (type) {
    case VT_BSTR: SysFreeString((BSTR)(UINT_PTR)value->word); break;
    case VT_DISPATCH:
    case VT_UNKNOWN: {
        IUnknown *unknown = (IUnknown *)(UINT_PTR)value->word;
        if (unknown)
            unknown->lpVtbl->Release(unknown);
        break;
    }
    case VT_VARIANT: VariantClear(&value->variant); break;
    default: break;
    }
}

// 屬性設定把值的型別以 0xFF 分隔後附加到參數字串，並呼叫設定函式；其他情況呼叫取得函式／方法。
HRESULT MFC_THISCALL MfcCommandTargetCallMemberFunc(MfcCommandTarget *target, const MfcDispatchEntry *entry,
                                                   WORD flags, VARIANT *result, DISPPARAMS *dp, UINT *arg_error) {
    MfcStateScope scope;
    MfcMaintainState(&scope, target->module);
    DispatchCall call = {.target = target, .dp = dp, .arg_error = arg_error};
    const BYTE *params = entry->parameters ? entry->parameters : (const BYTE *)"";
    BYTE *put_params = NULL;
    if (flags & (DISPATCH_PROPERTYPUT | DISPATCH_PROPERTYPUTREF)) {
        const size_t length = strlen((const char *)params);
        put_params = MfcOperatorNew(length + 3);
        if (!put_params) {
            MfcRestoreState(&scope);
            AfxThrowMemoryException();
        }
        memcpy(put_params, params, length);
        put_params[length] = dispatch_param_named;
        put_params[length + 1] = (BYTE)entry->type;
        put_params[length + 2] = 0;
        params = put_params;
        call.function = entry->set;
        call.result_type = VT_EMPTY;
    } else {
        call.function = entry->get;
        call.result_type = entry->type;
    }
    call.params = params;
    const void *throw_info = NULL;
    MfcException *exception = mfc_call_guarded(dispatch_call_body, &call, &throw_info);
    if (!exception && SUCCEEDED(call.result))
        bool_converter_to_variants(&call.converter);
    dispatch_call_release(&call);
    MfcOperatorDelete(put_params);
    MfcRestoreState(&scope);
    if (exception)
        mfc_rethrow(exception, throw_info);
    if (FAILED(call.result))
        return call.result;
    dispatch_store_result(result, call.result_type, &call.value);
    return S_OK;
}

// ---- 標準屬性（成員變數） ----

void MFC_THISCALL MfcCommandTargetGetStandardProp(MfcCommandTarget *target, const MfcDispatchEntry *entry,
                                                 VARIANT *result, UINT *arg_error) {
    BYTE *member = (BYTE *)target + entry->offset;
    if (entry->type != VT_VARIANT)
        result->vt = entry->type;
    switch (entry->type) {
    case VT_I2:
    case VT_UI2: result->iVal = *(SHORT *)(void *)member; break;
    case VT_I4:
    case VT_ERROR:
    case VT_UI4: result->lVal = *(LONG *)(void *)member; break;
    case VT_R4: result->fltVal = *(float *)(void *)member; break;
    case VT_R8:
    case VT_DATE: memcpy(&result->dblVal, member, sizeof(double)); break;
    case VT_CY:
    case VT_I8:
    case VT_UI8: memcpy(&result->llVal, member, sizeof(LONGLONG)); break;
    case VT_BSTR: result->bstrVal = MfcStringAllocSysStringW((const MfcString *)(void *)member); break;
    case VT_DISPATCH:
    case VT_UNKNOWN:
        result->punkVal = *(IUnknown **)(void *)member;
        if (result->punkVal)
            result->punkVal->lpVtbl->AddRef(result->punkVal);
        break;
    case VT_BOOL: result->boolVal = *(BOOL *)(void *)member ? VARIANT_TRUE : VARIANT_FALSE; break;
    case VT_VARIANT:
        if (FAILED(VariantCopy(result, (VARIANT *)(void *)member)))
            *arg_error = 0;
        break;
    case VT_DECIMAL:
    case 15: *arg_error = 0; break;
    case VT_I1:
    case VT_UI1: result->bVal = *member; break;
    default: break;
    }
}

typedef struct DispatchNotify {
    const void *function;
    MfcCommandTarget *target;
} DispatchNotify;

static void dispatch_notify_body(void *context) {
    const DispatchNotify *notify = context;
    ((void (MFC_THISCALL *)(MfcCommandTarget *))notify->function)(notify->target);
}

// 成員變數寫入後在模組狀態下呼叫通知函式。
HRESULT MFC_THISCALL MfcCommandTargetSetStandardProp(MfcCommandTarget *target, const MfcDispatchEntry *entry,
                                                    DISPPARAMS *dp, UINT *arg_error) {
    VARIANT converted;
    AfxVariantInit(&converted);
    const VARIANT *value = &dp->rgvarg[0];
    HRESULT result = S_OK;
    if (entry->type != VT_VARIANT && entry->type != value->vt) {
        result = VariantChangeType(&converted, (VARIANT *)value, 0, entry->type);
        if (FAILED(result)) {
            *arg_error = 0;
            return result;
        }
        value = &converted;
    }
    BYTE *member = (BYTE *)target + entry->offset;
    switch (entry->type) {
    case VT_I2:
    case VT_UI2: *(SHORT *)(void *)member = value->iVal; break;
    case VT_I4:
    case VT_ERROR:
    case VT_UI4: *(LONG *)(void *)member = value->lVal; break;
    case VT_R4: *(float *)(void *)member = value->fltVal; break;
    case VT_R8:
    case VT_DATE: memcpy(member, &value->dblVal, sizeof(double)); break;
    case VT_CY:
    case VT_I8:
    case VT_UI8: memcpy(member, &value->llVal, sizeof(LONGLONG)); break;
    case VT_BSTR: dispatch_set_text((MfcString *)(void *)member, value->bstrVal); break;
    case VT_BOOL: *(BOOL *)(void *)member = value->boolVal != VARIANT_FALSE; break;
    case VT_DISPATCH:
    case VT_UNKNOWN: {
        IUnknown *next = value->punkVal;
        IUnknown **slot = (IUnknown **)(void *)member;
        if (next)
            next->lpVtbl->AddRef(next);
        if (*slot)
            (*slot)->lpVtbl->Release(*slot);
        *slot = next;
        break;
    }
    case VT_VARIANT:
        if (FAILED(VariantCopy((VARIANT *)(void *)member, (VARIANT *)value)))
            *arg_error = 0;
        break;
    case VT_DECIMAL:
    case 15:
        *arg_error = 0;
        result = DISP_E_BADVARTYPE;
        break;
    case VT_I1:
    case VT_UI1: *member = value->bVal; break;
    default: break;
    }
    VariantClear(&converted);
    if (SUCCEEDED(result) && entry->set) {
        MfcStateScope scope;
        MfcMaintainState(&scope, target->module);
        DispatchNotify notify = {entry->set, target};
        const void *throw_info = NULL;
        MfcException *exception = mfc_call_guarded(dispatch_notify_body, &notify, &throw_info);
        MfcRestoreState(&scope);
        if (exception)
            mfc_rethrow(exception, throw_info);
    }
    return result;
}

// ---- 控制項事件接收 ----

// AFX_EVENT：事件、屬性要求／變更通知與資料來源通知共用的參數區塊。
typedef struct MfcEvent {
    int kind;
    DISPID dispid;
    DISPPARAMS *params;
    EXCEPINFO *exception;
    UINT *argument_error;
    BOOL property_changed;
    HRESULT result;
    int dsc_state;
    int dsc_reason;
} MfcEvent;

enum { event_kind_event = 0, event_kind_property_request = 1, event_kind_property_changed = 2, event_kind_dsc = 3 };

_Static_assert(sizeof(MfcEvent) == 36 && offsetof(MfcEvent, argument_error) == 16 && offsetof(MfcEvent, result) == 24 &&
               offsetof(MfcEvent, dsc_state) == 28, "x86 AFX_EVENT");

static const MfcEventSinkMap *event_sink_map_of(const MfcCommandTarget *target) {
    return target->vtable->event_sink_map ? target->vtable->event_sink_map(target) : MfcCommandTargetThisEventSinkMap();
}

// 事件項目的 offset 欄區分事件（0）與屬性／資料來源通知（1）；控制項編號可為單一、全部（-1）或範圍。
const MfcEventSinkEntry *WINAPI MfcCommandTargetGetEventSinkEntry(MfcCommandTarget *target, UINT id, MfcEvent *event) {
    if (!event)
        AfxThrowInvalidArgException();
    const LONG kind = event->kind != event_kind_event;
    for (const MfcEventSinkMap *map = event_sink_map_of(target); map; map = map->base ? map->base() : NULL) {
        for (const MfcEventSinkEntry *entry = map->entries; entry->dispatch.offset != -1; ++entry) {
            if (entry->dispatch.id != event->dispid || entry->dispatch.offset != kind)
                continue;
            if (entry->last_id == UINT_MAX) {
                if (entry->first_id == UINT_MAX || entry->first_id == id)
                    return entry;
            } else if (entry->first_id <= id && id <= entry->last_id) {
                return entry;
            }
        }
    }
    return NULL;
}

typedef struct EventCall {
    MfcCommandTarget *target;
    const MfcEventSinkEntry *entry;
    UINT id;
    MfcEvent *event;
    BOOL ranged;
    BOOL handled;
    HRESULT result;
    UINT arg_error;
    VARIANT *arguments;
} EventCall;

typedef BOOL (MFC_THISCALL *EventRequest)(MfcCommandTarget *, BOOL *);
typedef BOOL (MFC_THISCALL *EventRequestRange)(MfcCommandTarget *, UINT, BOOL *);
typedef BOOL (MFC_THISCALL *EventChanged)(MfcCommandTarget *);
typedef BOOL (MFC_THISCALL *EventChangedRange)(MfcCommandTarget *, UINT);
typedef BOOL (MFC_THISCALL *EventDsc)(MfcCommandTarget *, int, int, BOOL *);
typedef BOOL (MFC_THISCALL *EventDscRange)(MfcCommandTarget *, UINT, int, int, BOOL *);

static void event_call_body(void *context) {
    EventCall *call = context;
    const MfcDispatchEntry *entry = &call->entry->dispatch;
    MfcCommandTarget *target = call->target;
    BOOL accepted = TRUE;
    switch (call->event->kind) {
    case event_kind_event: {
        VARIANT value;
        AfxVariantInit(&value);
        DISPPARAMS *dp = call->event->params;
        DISPPARAMS ranged;
        // 範圍事件的處理函式第一個參數是控制項編號，附加在反序引數陣列的最後。
        if (call->ranged) {
            ranged = *dp;
            const UINT count = ranged.cArgs + 1;
            if (!count || count > UINT_MAX / sizeof(VARIANT))
                AfxThrowMemoryException();
            call->arguments = mfc_allocate((size_t)count * sizeof(VARIANT));
            if (ranged.cArgs)
                memcpy(call->arguments, dp->rgvarg, (size_t)ranged.cArgs * sizeof(VARIANT));
            AfxVariantInit(&call->arguments[count - 1]);
            call->arguments[count - 1].vt = VT_I4;
            call->arguments[count - 1].lVal = (LONG)call->id;
            ranged.rgvarg = call->arguments;
            ranged.cArgs = count;
            dp = &ranged;
        }
        call->result = MfcCommandTargetCallMemberFunc(target, entry, DISPATCH_METHOD, &value, dp, &call->arg_error);
        call->handled = value.iVal;
        return;
    }
    case event_kind_property_request:
        call->handled = call->ranged ? ((EventRequestRange)entry->get)(target, call->id, &accepted)
                                     : ((EventRequest)entry->get)(target, &accepted);
        call->result = accepted ? S_OK : S_FALSE;
        return;
    case event_kind_property_changed:
        call->handled = call->ranged ? ((EventChangedRange)entry->set)(target, call->id)
                                     : ((EventChanged)entry->set)(target);
        call->result = S_OK;
        return;
    case event_kind_dsc:
        call->handled = call->ranged
            ? ((EventDscRange)entry->get)(target, call->id, call->event->dsc_state, call->event->dsc_reason, &accepted)
            : ((EventDsc)entry->get)(target, call->event->dsc_state, call->event->dsc_reason, &accepted);
        call->result = accepted ? S_OK : S_FALSE;
        return;
    default: return;
    }
}

// 有 handler_info 時只回報處理者；否則呼叫處理函式，例外轉成 DISP_E_EXCEPTION 並填入事件的 EXCEPINFO。
BOOL MFC_THISCALL MfcCommandTargetOnEvent(MfcCommandTarget *target, UINT id, MfcEvent *event,
                                         MfcCommandHandlerInfo *info) {
    const MfcEventSinkEntry *entry = MfcCommandTargetGetEventSinkEntry(target, id, event);
    if (!entry)
        return FALSE;
    if (info) {
        info->target = target;
        if (event->kind == event_kind_event || event->kind == event_kind_property_request)
            info->method = entry->dispatch.get;
        else if (event->kind == event_kind_property_changed)
            info->method = entry->dispatch.set;
        return info->method != NULL;
    }
    EventCall call = {target, entry, id, event, entry->last_id != UINT_MAX, FALSE, S_OK, UINT_MAX, NULL};
    MfcException *exception = mfc_call_guarded(event_call_body, &call, NULL);
    MfcOperatorDelete(call.arguments);
    if (exception) {
        if (event->exception)
            MfcOleDispatchExceptionProcess(event->exception, exception);
        MfcExceptionDelete(exception);
        call.result = DISP_E_EXCEPTION;
        call.handled = FALSE;
    }
    if (FAILED(call.result) && event->argument_error && call.arg_error != UINT_MAX)
        *event->argument_error = call.arg_error;
    event->result = call.result;
    return call.handled;
}

// ---- OLE 動詞 ----

static const MfcMessageMap *verb_message_map(const MfcCommandTarget *target) {
    return target->vtable->message_map ? target->vtable->message_map(target) : MfcCommandTargetThisMessageMap();
}

typedef BOOL (MFC_THISCALL *VerbHandler)(MfcCommandTarget *, MSG *, HWND, const RECT *);

// 負的動詞編號是標準動詞（ON_STDOLEVERB）；非負編號依序對應所有具名動詞（ON_OLEVERB）。
BOOL MFC_THISCALL MfcCommandTargetDoOleVerb(MfcCommandTarget *target, LONG verb, MSG *message, HWND parent,
                                           const RECT *rect) {
    const MfcMessageMapEntry *found = NULL;
    LONG index = -1;
    for (const MfcMessageMap *map = verb_message_map(target); map->base && !found; map = map->base()) {
        if (verb < 0) {
            found = AfxFindMessageEntry(map->entries, ole_verb_message, 0, (UINT)verb);
            continue;
        }
        for (const MfcMessageMapEntry *entry = AfxFindMessageEntry(map->entries, ole_verb_message, 0, ole_verb_named_id);
             entry; entry = AfxFindMessageEntry(entry + 1, ole_verb_message, 0, ole_verb_named_id)) {
            if (++index >= verb) {
                found = entry;
                break;
            }
        }
    }
    if (!found)
        return FALSE;
    if (((VerbHandler)found->method)(target, message, parent, rect))
        return TRUE;
    AfxThrowOleException(S_OK);
}

static const MfcEnumArrayVtable enum_verb_vtable;

typedef struct VerbList {
    OLEVERB *items;
    INT_PTR count, capacity;
    MfcString name;
} VerbList;

static void verb_list_add(VerbList *list, UINT name_id) {
    if (list->count == list->capacity) {
        const INT_PTR capacity = list->capacity + ole_verb_grow;
        OLEVERB *grown = mfc_allocate((size_t)capacity * sizeof(OLEVERB));
        if (list->count)
            memcpy(grown, list->items, (size_t)list->count * sizeof(OLEVERB));
        MfcOperatorDelete(list->items);
        list->items = grown;
        list->capacity = capacity;
    }
    const HINSTANCE module = AfxFindStringResourceHandle(name_id);
    if (!module || !MfcStringLoadStringInstanceW(&list->name, module, name_id))
        MfcStringSetStringW(&list->name, L"<unnamed verb>");
    OLEVERB *verb = &list->items[list->count];
    const WCHAR *text = list->name.characters;
    const size_t bytes = (wcslen(text) + 1) * sizeof(WCHAR);
    verb->lVerb = (LONG)list->count;
    verb->lpszVerbName = CoTaskMemAlloc(bytes);
    if (verb->lpszVerbName)
        memcpy(verb->lpszVerbName, text, bytes);
    verb->fuFlags = 0;
    verb->grfAttribs = OLEVERBATTRIB_ONCONTAINERMENU;
    ++list->count;
}

typedef struct VerbEnumeration {
    MfcCommandTarget *target;
    VerbList list;
    MfcEnumArray *verbs;
} VerbEnumeration;

static void verb_enumeration_body(void *context) {
    VerbEnumeration *enumeration = context;
    for (const MfcMessageMap *map = verb_message_map(enumeration->target); map->base; map = map->base()) {
        for (const MfcMessageMapEntry *entry = AfxFindMessageEntry(map->entries, ole_verb_message, 0, ole_verb_named_id);
             entry; entry = AfxFindMessageEntry(entry + 1, ole_verb_message, 0, ole_verb_named_id))
            verb_list_add(&enumeration->list, entry->signature);
    }
    if (enumeration->list.count > 0) {
        MfcEnumArray *verbs = MfcEnumArrayConstruct(mfc_allocate(sizeof(MfcEnumArray)), sizeof(OLEVERB),
                                                    enumeration->list.items, (UINT)enumeration->list.count, TRUE);
        verbs->target.vtable = &enum_verb_vtable.target;
        enumeration->list.items = NULL;
        enumeration->verbs = verbs;
    }
}

// 收集訊息表中的具名動詞（名稱來自資源字串），交給 CEnumOleVerb 列舉；沒有具名動詞時回傳 FALSE。
BOOL MFC_THISCALL MfcCommandTargetEnumOleVerbs(MfcCommandTarget *target, IEnumOLEVERB **out) {
    if (!out)
        AfxThrowInvalidArgException();
    VerbEnumeration enumeration = {.target = target};
    MfcStringInit(&enumeration.list.name);
    const void *throw_info = NULL;
    MfcException *exception = mfc_call_guarded(verb_enumeration_body, &enumeration, &throw_info);
    MfcStringDestroy(&enumeration.list.name);
    if (enumeration.list.items) {
        for (INT_PTR index = 0; index < enumeration.list.count; ++index)
            CoTaskMemFree(enumeration.list.items[index].lpszVerbName);
        MfcOperatorDelete(enumeration.list.items);
    }
    if (exception)
        mfc_rethrow(exception, throw_info);
    *out = enumeration.verbs ? (IEnumOLEVERB *)(void *)&enumeration.verbs->enum_void : NULL;
    return enumeration.verbs != NULL;
}

// CEnumOleVerb：來源擁有各動詞名稱；取出時另外複製一份交給呼叫端。
void MFC_THISCALL MfcEnumOleVerbDestruct(MfcEnumArray *verbs) {
    verbs->target.vtable = &enum_verb_vtable.target;
    if (!verbs->cloned_from) {
        OLEVERB *items = (OLEVERB *)(void *)verbs->elements;
        for (UINT index = 0; index < verbs->count; ++index)
            CoTaskMemFree(items[index].lpszVerbName);
    }
    MfcEnumArrayDestruct(verbs);
}

static void *MFC_THISCALL enum_verb_delete(MfcEnumArray *verbs, UINT flags) {
    return object_delete(verbs, flags, (MfcObjectDestructor)MfcEnumOleVerbDestruct, sizeof(MfcEnumArray));
}

BOOL MFC_THISCALL MfcEnumOleVerbOnNext(MfcEnumArray *verbs, void *out) {
    if (!MfcEnumArrayOnNext(verbs, out))
        return FALSE;
    OLEVERB *verb = out;
    if (verb->lpszVerbName) {
        const size_t bytes = (wcslen(verb->lpszVerbName) + 1) * sizeof(WCHAR);
        WCHAR *copy = CoTaskMemAlloc(bytes);
        if (!copy)
            AfxThrowMemoryException();
        memcpy(copy, verb->lpszVerbName, bytes);
        verb->lpszVerbName = copy;
    }
    return TRUE;
}

// 複製品仍是 CEnumOleVerb，取出時同樣複製名稱並保有 IEnumOLEVERB 的介面對應；名稱陣列由來源擁有。
static MfcEnumArray *MFC_THISCALL enum_verb_clone(MfcEnumArray *verbs) {
    MfcEnumArray *clone = MfcEnumArrayConstruct(mfc_allocate(sizeof(MfcEnumArray)), sizeof(OLEVERB), verbs->elements,
                                                verbs->count, FALSE);
    clone->target.vtable = &enum_verb_vtable.target;
    clone->position = verbs->position;
    return clone;
}

const MfcInterfaceMap *WINAPI MfcEnumOleVerbThisInterfaceMap(void) {
    static const MfcInterfaceMapEntry entries[] = {{&IID_IEnumOLEVERB, offsetof(MfcEnumArray, enum_void)}, {NULL, -1}};
    static const MfcInterfaceMap map = {MfcCommandTargetThisInterfaceMap, entries};
    return &map;
}

static const MfcInterfaceMap *MFC_THISCALL enum_verb_interface_map(const void *object) {
    (void)object;
    return MfcEnumOleVerbThisInterfaceMap();
}

static const MfcEnumArrayVtable enum_verb_vtable = {
    .target = {OLE_COMMAND_TARGET_VTABLE(enum_verb_delete, enum_verb_interface_map)},
    .on_next = MfcEnumOleVerbOnNext, .on_skip = MfcEnumArrayOnSkip, .on_reset = MfcEnumArrayOnReset,
    .on_clone = enum_verb_clone,
};

// ---- COleDispatchImpl：CCmdTarget 的 IDispatch 部件 ----

typedef struct MfcDispatchImplVtable {
    IDispatchVtbl com;
    void (MFC_THISCALL *disconnect)(IDispatch *);
} MfcDispatchImplVtable;

static const MfcDispatchImplVtable dispatch_impl_vtable;

static MfcCommandTarget *dispatch_owner(IDispatch *part) {
    return (MfcCommandTarget *)(void *)((BYTE *)part - offsetof(MfcCommandTarget, dispatch));
}

HRESULT WINAPI MfcOleDispatchImplQueryInterface(IDispatch *part, REFIID id, void **out) {
    return MfcCommandTargetExternalQuery(dispatch_owner(part), id, out);
}

ULONG WINAPI MfcOleDispatchImplAddRef(IDispatch *part) { return MfcCommandTargetExternalAddRef(dispatch_owner(part)); }

ULONG WINAPI MfcOleDispatchImplRelease(IDispatch *part) { return MfcCommandTargetExternalRelease(dispatch_owner(part)); }

HRESULT WINAPI MfcOleDispatchImplGetTypeInfoCount(IDispatch *part, UINT *count) {
    const MfcCommandTarget *target = dispatch_owner(part);
    *count = target->vtable->get_type_info_count ? target->vtable->get_type_info_count(target) : 0;
    return S_OK;
}

HRESULT WINAPI MfcOleDispatchImplGetTypeInfo(IDispatch *part, UINT index, LCID locale, ITypeInfo **info) {
    MfcCommandTarget *target = dispatch_owner(part);
    GUID id;
    if (index || !dispatch_interface_id(target, &id))
        return DISP_E_BADINDEX;
    return MfcCommandTargetGetTypeInfo(target, locale, &id, info);
}

// 指定地區設定時先查型別資訊；否則（或取不到型別資訊時）只對第一個名稱查派送表，其餘具名參數一律未知。
HRESULT WINAPI MfcOleDispatchImplGetIDsOfNames(IDispatch *part, REFIID riid, LPOLESTR *names, UINT count,
                                              LCID locale, DISPID *ids) {
    if (!IsEqualGUID(riid, &dispatch_null_guid))
        return DISP_E_UNKNOWNINTERFACE;
    if (!count)
        return E_INVALIDARG;
    HRESULT failure = DISP_E_UNKNOWNNAME;
    if (locale) {
        ITypeInfo *info = NULL;
        HRESULT result = part->lpVtbl->GetTypeInfo(part, 0, locale, &info);
        if (SUCCEEDED(result)) {
            result = info->lpVtbl->GetIDsOfNames(info, names, count, ids);
            info->lpVtbl->Release(info);
            return result == TYPE_E_ELEMENTNOTFOUND ? DISP_E_UNKNOWNNAME : result;
        }
        failure = result;
    }
    MfcCommandTarget *target = dispatch_owner(part);
    ids[0] = MfcCommandTargetMemberIDFromName(dispatch_map_of(target), names[0] ? names[0] : L"");
    if (ids[0] == DISPID_UNKNOWN)
        failure = DISP_E_UNKNOWNNAME;
    else if (count == 1)
        return S_OK;
    for (UINT index = 1; index < count; ++index)
        ids[index] = DISPID_UNKNOWN;
    return failure;
}

typedef struct InvokeCall {
    MfcCommandTarget *target;
    const MfcDispatchEntry *entry;
    WORD flags;
    VARIANT *result;
    DISPPARAMS *params;
    UINT arg_error;
    HRESULT status;
} InvokeCall;

static void invoke_body(void *context) {
    InvokeCall *call = context;
    if (!call->entry->get) {
        if (call->params->cArgs == 0) {
            MfcCommandTargetGetStandardProp(call->target, call->entry, call->result, &call->arg_error);
            call->status = S_OK;
        } else {
            call->status = MfcCommandTargetSetStandardProp(call->target, call->entry, call->params, &call->arg_error);
        }
    } else {
        call->status = MfcCommandTargetCallMemberFunc(call->target, call->entry, call->flags, call->result,
                                                      call->params, &call->arg_error);
    }
}

static HRESULT invoke_finish(HRESULT result, VARIANT *saved_slot, const VARIANT *saved, UINT arg_error,
                             UINT *arg_error_out) {
    if (saved_slot) {
        VariantClear(saved_slot);
        *saved_slot = *saved;
    }
    if (result && arg_error_out && arg_error != UINT_MAX)
        *arg_error_out = arg_error;
    return result;
}

// IDispatch::Invoke：屬性當方法呼叫時依引數數量轉成取得或設定；PROPERTYPUT 的物件值先取其預設值、
// 物件型屬性改對目前的物件設定預設值（let 語義）；沒有參數的物件型屬性收到引數時轉給該物件做索引。
HRESULT WINAPI MfcOleDispatchImplInvoke(IDispatch *part, DISPID id, REFIID riid, LCID locale, WORD flags,
                                       DISPPARAMS *caller_params, VARIANT *result, EXCEPINFO *excepinfo,
                                       UINT *arg_error_out) {
    MfcCommandTarget *target = dispatch_owner(part);
    if (!caller_params)
        return E_INVALIDARG;
    if (result)
        AfxVariantInit(result);
    if (!IsEqualGUID(riid, &dispatch_null_guid))
        return DISP_E_UNKNOWNINTERFACE;
    if (!dispatch_invoke_allowed(target, id))
        return E_UNEXPECTED;
    DISPPARAMS params = *caller_params;
    if (params.cNamedArgs && (params.cNamedArgs != 1 || params.rgdispidNamedArgs[0] != DISPID_PROPERTYPUT))
        return DISP_E_NONAMEDARGS;
    const MfcDispatchEntry *entry = MfcCommandTargetGetDispEntry(target, id);
    if (!entry)
        return DISP_E_MEMBERNOTFOUND;
    WORD put_bits;
    if (flags == DISPATCH_METHOD && (!entry->get || entry->set)) {
        const UINT expected = entry->parameters ? (UINT)strlen((const char *)entry->parameters) : 0;
        if (params.cArgs > expected) {
            flags = DISPATCH_PROPERTYPUTREF;
            params.cNamedArgs = 1;
            put_bits = DISPATCH_PROPERTYPUTREF;
        } else {
            flags = DISPATCH_PROPERTYGET;
            put_bits = 0;
        }
    } else {
        put_bits = flags & (DISPATCH_PROPERTYPUT | DISPATCH_PROPERTYPUTREF);
    }
    if (put_bits) {
        result = NULL;
        if (entry->get && !entry->set)
            return DISP_E_TYPEMISMATCH;
    }

    UINT arg_error = UINT_MAX;
    VARIANT *saved_slot = NULL;
    VARIANT saved;
    AfxVariantInit(&saved);
    saved.vt = VT_ERROR;
    VARIANT temporary;
    AfxVariantInit(&temporary);
    if (flags == DISPATCH_PROPERTYPUT) {
        HRESULT step = S_OK;
        VARIANT *value = &params.rgvarg[0];
        if (value->vt == VT_DISPATCH && value->pdispVal) {
            saved_slot = value;
            saved = *value;
            AfxVariantInit(value);
            DISPPARAMS none = {0};
            step = saved.pdispVal->lpVtbl->Invoke(saved.pdispVal, DISPID_VALUE, riid, locale, DISPATCH_PROPERTYGET,
                                                  &none, value, excepinfo, arg_error_out);
        }
        if (step == S_OK && entry->type == VT_DISPATCH) {
            // let：取得目前的物件屬性，改對該物件設定預設值。
            DISPPARAMS indices = {0};
            if (entry->parameters) {
                indices.rgvarg = params.rgvarg + 1;
                indices.cArgs = params.cArgs - 1;
            }
            step = part->lpVtbl->Invoke(part, id, riid, locale, DISPATCH_METHOD | DISPATCH_PROPERTYGET, &indices,
                                        &temporary, excepinfo, arg_error_out);
            if (step == S_OK) {
                if (temporary.vt == VT_DISPATCH && temporary.pdispVal) {
                    DISPPARAMS assign = params;
                    if (entry->parameters)
                        assign.cArgs = params.cNamedArgs;
                    IDispatch *current = temporary.pdispVal;
                    step = current->lpVtbl->Invoke(current, DISPID_VALUE, riid, locale, DISPATCH_PROPERTYPUT, &assign,
                                                   result, excepinfo, arg_error_out);
                } else {
                    step = DISP_E_TYPEMISMATCH;
                }
            }
            VariantClear(&temporary);
            if (step != DISP_E_MEMBERNOTFOUND)
                return invoke_finish(step, saved_slot, &saved, arg_error, arg_error_out);
        } else if (step != S_OK && step != DISP_E_MEMBERNOTFOUND) {
            return invoke_finish(step, saved_slot, &saved, arg_error, arg_error_out);
        }
        // 成員不存在時還原原本的物件值走一般設定；預設值轉換成功時保留轉換結果，結束時才還原。
        if (step == DISP_E_MEMBERNOTFOUND && saved_slot) {
            VariantClear(saved_slot);
            *saved_slot = saved;
            saved_slot = NULL;
        }
    }

    const UINT original_args = params.cArgs;
    if (flags & (DISPATCH_METHOD | DISPATCH_PROPERTYGET)) {
        if (!(flags & DISPATCH_METHOD)) {
            if (entry->type == VT_EMPTY)
                return DISP_E_BADPARAMCOUNT;
            if (!result)
                return DISP_E_PARAMNOTOPTIONAL;
        }
        if (!entry->parameters && params.cArgs) {
            if (entry->type != VT_DISPATCH)
                return DISP_E_BADPARAMCOUNT;
            params.cArgs = 0;
            if (!result)
                result = &temporary;
        }
    }
    if (params.cArgs > 1 && put_bits && !entry->get)
        return invoke_finish(DISP_E_BADPARAMCOUNT, saved_slot, &saved, arg_error, arg_error_out);
    if (!entry->get && params.cArgs == 0 && !result)
        return invoke_finish(DISP_E_PARAMNOTOPTIONAL, saved_slot, &saved, arg_error, arg_error_out);

    const BOOL expected = target->result_expected;
    target->result_expected = result != NULL;
    InvokeCall call = {target, entry, flags, result, &params, UINT_MAX, S_OK};
    MfcException *exception = mfc_call_guarded(invoke_body, &call, NULL);
    HRESULT status = call.status;
    arg_error = call.arg_error;
    if (exception) {
        if (MfcObjectIsKindOf(exception, &mfc_class_COleException)) {
            status = ((const MfcOleException *)exception)->result;
        } else {
            MfcStateScope scope;
            MfcMaintainState(&scope, target->module);
            if (excepinfo)
                MfcOleDispatchExceptionProcess(excepinfo, exception);
            MfcRestoreState(&scope);
            status = DISP_E_EXCEPTION;
        }
        MfcExceptionDelete(exception);
    }
    target->result_expected = expected;
    if (status == S_OK && original_args > params.cArgs) {
        if (result->vt == VT_DISPATCH && result->pdispVal) {
            IDispatch *object = result->pdispVal;
            params.cArgs = original_args;
            VARIANT *forward = result == &temporary ? NULL : result;
            if (forward)
                AfxVariantInit(forward);
            status = object->lpVtbl->Invoke(object, DISPID_VALUE, riid, locale, flags, &params, forward, excepinfo,
                                            arg_error_out);
            object->lpVtbl->Release(object);
        } else {
            status = DISP_E_TYPEMISMATCH;
        }
    }
    return invoke_finish(status, saved_slot, &saved, arg_error, arg_error_out);
}

void MFC_THISCALL MfcOleDispatchImplDisconnect(IDispatch *part) {
    MfcCommandTargetExternalDisconnect(dispatch_owner(part));
}

static const MfcDispatchImplVtable dispatch_impl_vtable = {
    {MfcOleDispatchImplQueryInterface, MfcOleDispatchImplAddRef, MfcOleDispatchImplRelease,
     MfcOleDispatchImplGetTypeInfoCount, MfcOleDispatchImplGetTypeInfo, MfcOleDispatchImplGetIDsOfNames,
     MfcOleDispatchImplInvoke},
    MfcOleDispatchImplDisconnect,
};

// ---- CCmdTarget 的自動化入口 ----

void MFC_THISCALL MfcCommandTargetEnableAutomation(MfcCommandTarget *target) {
    target->dispatch.lpVtbl = (IDispatchVtbl *)&dispatch_impl_vtable.com;
}

IDispatch *MFC_THISCALL MfcCommandTargetGetIDispatch(MfcCommandTarget *target, BOOL add_ref) {
    if (add_ref)
        MfcCommandTargetExternalAddRef(target);
    return (IDispatch *)MfcCommandTargetGetInterface(target, &IID_IDispatch);
}

MfcCommandTarget *WINAPI MfcCommandTargetFromIDispatch(IDispatch *dispatch) {
    return dispatch && dispatch->lpVtbl == &dispatch_impl_vtable.com ? dispatch_owner(dispatch) : NULL;
}

BOOL MFC_THISCALL MfcCommandTargetIsResultExpected(MfcCommandTarget *target) {
    const BOOL expected = target->result_expected;
    target->result_expected = TRUE;
    return expected;
}

void MFC_THISCALL __attribute__((noreturn)) MfcCommandTargetGetNotSupported(MfcCommandTarget *target) {
    (void)target;
    MfcAfxThrowOleDispatchExceptionId(dispatch_not_supported_get, dispatch_not_supported_get, UINT_MAX);
}

void MFC_THISCALL __attribute__((noreturn)) MfcCommandTargetSetNotSupported(MfcCommandTarget *target) {
    (void)target;
    MfcAfxThrowOleDispatchExceptionId(dispatch_not_supported_set, dispatch_not_supported_set, UINT_MAX);
}

// ---- COleDispatchDriver ----

typedef struct MfcOleDispatchDriver {
    IDispatch *dispatch;
    BOOL auto_release;
} MfcOleDispatchDriver;

_Static_assert(sizeof(MfcOleDispatchDriver) == 8, "x86 COleDispatchDriver");

MfcOleDispatchDriver *MFC_THISCALL MfcOleDispatchDriverConstruct(MfcOleDispatchDriver *driver) {
    driver->dispatch = NULL;
    driver->auto_release = TRUE;
    return driver;
}

// 與 CSize(int, int) 等兩欄位建構式共用同一份程式碼（COMDAT 合併）。
MfcOleDispatchDriver *MFC_THISCALL MfcOleDispatchDriverConstructAttach(MfcOleDispatchDriver *driver,
                                                                      IDispatch *dispatch, BOOL auto_release) {
    driver->dispatch = dispatch;
    driver->auto_release = auto_release;
    return driver;
}

MfcOleDispatchDriver *MFC_THISCALL MfcOleDispatchDriverConstructCopy(MfcOleDispatchDriver *driver,
                                                                    const MfcOleDispatchDriver *source) {
    driver->dispatch = source->dispatch;
    if (driver->dispatch)
        driver->dispatch->lpVtbl->AddRef(driver->dispatch);
    driver->auto_release = TRUE;
    return driver;
}

const MfcOleDispatchDriver *MFC_THISCALL MfcOleDispatchDriverAssign(MfcOleDispatchDriver *driver,
                                                                   const MfcOleDispatchDriver *source) {
    if (driver != source) {
        IDispatch *before = driver->dispatch;
        driver->dispatch = source->dispatch;
        if (driver->dispatch)
            driver->dispatch->lpVtbl->AddRef(driver->dispatch);
        if (before && driver->auto_release)
            before->lpVtbl->Release(before);
        driver->auto_release = TRUE;
    }
    return driver;
}

void MFC_THISCALL MfcOleDispatchDriverReleaseDispatch(MfcOleDispatchDriver *driver) {
    if (driver->dispatch) {
        if (driver->auto_release)
            driver->dispatch->lpVtbl->Release(driver->dispatch);
        driver->dispatch = NULL;
    }
}

void MFC_THISCALL MfcOleDispatchDriverAttachDispatch(MfcOleDispatchDriver *driver, IDispatch *dispatch,
                                                    BOOL auto_release) {
    MfcOleDispatchDriverReleaseDispatch(driver);
    driver->dispatch = dispatch;
    driver->auto_release = auto_release;
}

// 建立 COM 物件（不接受遠端伺服器內容時退回同程序與本機伺服器）、讓它進入執行狀態後取得 IDispatch。
BOOL MFC_THISCALL MfcOleDispatchDriverCreateDispatch(MfcOleDispatchDriver *driver, REFCLSID clsid,
                                                    MfcOleException *error) {
    driver->auto_release = TRUE;
    IUnknown *unknown = NULL;
    HRESULT result = CoCreateInstance(clsid, NULL, CLSCTX_ALL, &IID_IUnknown, (void **)&unknown);
    if (result == E_INVALIDARG)
        result = CoCreateInstance(clsid, NULL, CLSCTX_INPROC_SERVER | CLSCTX_INPROC_HANDLER | CLSCTX_LOCAL_SERVER,
                                  &IID_IUnknown, (void **)&unknown);
    if (SUCCEEDED(result))
        result = OleRun(unknown);
    if (SUCCEEDED(result)) {
        IDispatch *dispatch = NULL;
        if (FAILED(unknown->lpVtbl->QueryInterface(unknown, &IID_IDispatch, (void **)&dispatch)))
            dispatch = NULL;
        driver->dispatch = dispatch;
        if (dispatch) {
            unknown->lpVtbl->Release(unknown);
            return TRUE;
        }
        result = E_NOINTERFACE;
    }
    if (unknown)
        unknown->lpVtbl->Release(unknown);
    if (error)
        error->result = result;
    return FALSE;
}

HRESULT WINAPI AfxGetClassIDFromString(LPCWSTR, LPCLSID);

BOOL MFC_THISCALL MfcOleDispatchDriverCreateDispatchName(MfcOleDispatchDriver *driver, const WCHAR *program_id,
                                                        MfcOleException *error) {
    CLSID clsid;
    const HRESULT result = AfxGetClassIDFromString(program_id, &clsid);
    if (FAILED(result)) {
        if (error)
            error->result = result;
        return FALSE;
    }
    return MfcOleDispatchDriverCreateDispatch(driver, &clsid, error);
}

typedef struct DriverInvoke {
    MfcOleDispatchDriver *driver;
    DISPID id;
    WORD flags;
    VARTYPE result_type;
    void *result_out;
    const BYTE *params;
    va_list arguments;
    DISPPARAMS dp;
    MfcVariantBoolConverter converter;
} DriverInvoke;

// 依參數字串從 va_list 取出引數，反序填入 VARIANT 陣列；BSTR 參數另外配置，呼叫後釋放。
static void driver_fill_arguments(void *context) {
    DriverInvoke *invoke = context;
    VARIANT *argument = invoke->dp.rgvarg + invoke->dp.cArgs;
    for (const BYTE *param = invoke->params; param && *param; ++param) {
        --argument;
        VARTYPE type = *param;
        if (type & dispatch_param_byref)
            type = (VARTYPE)((type & ~dispatch_param_byref) | VT_BYREF);
        argument->vt = type;
        switch (type) {
        case VT_I2: argument->iVal = (SHORT)va_arg(invoke->arguments, int); break;
        case VT_UI2: argument->uiVal = (USHORT)va_arg(invoke->arguments, int); break;
        case VT_I4: argument->lVal = va_arg(invoke->arguments, LONG); break;
        case VT_R4: argument->fltVal = (float)va_arg(invoke->arguments, double); break;
        case VT_R8:
        case VT_DATE: argument->dblVal = va_arg(invoke->arguments, double); break;
        case VT_CY: argument->cyVal = *va_arg(invoke->arguments, CY *); break;
        case VT_BSTR: {
            const WCHAR *text = va_arg(invoke->arguments, const WCHAR *);
            argument->bstrVal = SysAllocString(text);
            if (text && !argument->bstrVal)
                AfxThrowMemoryException();
            break;
        }
        case VT_DISPATCH: argument->pdispVal = va_arg(invoke->arguments, IDispatch *); break;
        case VT_ERROR: argument->scode = va_arg(invoke->arguments, SCODE); break;
        case VT_BOOL: argument->boolVal = va_arg(invoke->arguments, BOOL) ? VARIANT_TRUE : VARIANT_FALSE; break;
        case VT_VARIANT: *argument = *va_arg(invoke->arguments, VARIANT *); break;
        case VT_UNKNOWN: argument->punkVal = va_arg(invoke->arguments, IUnknown *); break;
        case VT_I1: argument->cVal = (CHAR)va_arg(invoke->arguments, int); break;
        case VT_UI1: argument->bVal = (BYTE)va_arg(invoke->arguments, int); break;
        case VT_UI4: argument->ulVal = va_arg(invoke->arguments, ULONG); break;
        case VT_I8: argument->llVal = va_arg(invoke->arguments, LONGLONG); break;
        case VT_UI8: argument->ullVal = va_arg(invoke->arguments, ULONGLONG); break;
        case VT_BOOL | VT_BYREF: {
            // 呼叫端的 BOOL 就地改成 VARIANT_BOOL，呼叫後再轉回 BOOL。
            BOOL *value = va_arg(invoke->arguments, BOOL *);
            if (!value)
                AfxThrowInvalidArgException();
            VARIANT_BOOL *variant = (VARIANT_BOOL *)(void *)value;
            *variant = *value ? VARIANT_TRUE : VARIANT_FALSE;
            argument->pboolVal = variant;
            bool_converter_add(&invoke->converter, value, variant, FALSE);
            break;
        }
        default:
            if (type & VT_BYREF)
                argument->byref = va_arg(invoke->arguments, void *);
            break;
        }
    }
}

static void driver_free_arguments(DriverInvoke *invoke) {
    if (!invoke->dp.rgvarg)
        return;
    const BYTE *param = invoke->params;
    for (UINT index = invoke->dp.cArgs; param && *param && index; ++param) {
        --index;
        if (*param == VT_BSTR)
            SysFreeString(invoke->dp.rgvarg[index].bstrVal);
    }
    MfcOperatorDelete(invoke->dp.rgvarg);
    invoke->dp.rgvarg = NULL;
}

static void driver_store_result(VARTYPE type, void *out, VARIANT *value) {
    if (!out) {
        VariantClear(value);
        return;
    }
    switch (type) {
    case VT_I2:
    case VT_UI2: *(SHORT *)out = value->iVal; break;
    case VT_I4:
    case VT_DISPATCH:
    case VT_ERROR:
    case VT_UNKNOWN:
    case VT_UI4: *(LONG *)out = value->lVal; break;
    case VT_R4: *(float *)out = value->fltVal; break;
    case VT_R8:
    case VT_DATE: *(double *)out = value->dblVal; break;
    case VT_CY:
    case VT_I8:
    case VT_UI8: memcpy(out, &value->llVal, sizeof(LONGLONG)); break;
    case VT_BSTR:
        AfxBSTR2CString(out, value->bstrVal);
        SysFreeString(value->bstrVal);
        break;
    case VT_BOOL: *(BOOL *)out = value->boolVal != VARIANT_FALSE; break;
    case VT_VARIANT: *(VARIANT *)out = *value; break;
    case VT_I1:
    case VT_UI1: *(BYTE *)out = value->bVal; break;
    default: break;
    }
}

// 以 IDispatch::Invoke 呼叫成員；失敗時 DISP_E_EXCEPTION 轉成 COleDispatchException，其他錯誤轉成 COleException，
// 結果依 result_type 轉型後寫入 result_out（BSTR 寫入 CString）。
void MFC_THISCALL MfcOleDispatchDriverInvokeHelperV(MfcOleDispatchDriver *driver, DISPID id, WORD flags,
                                                   VARTYPE result_type, void *result_out, const BYTE *params,
                                                   va_list arguments) {
    if (!driver->dispatch)
        return;
    DriverInvoke invoke = {.driver = driver, .id = id, .flags = flags, .result_type = result_type,
                           .result_out = result_out, .params = params};
    va_copy(invoke.arguments, arguments);
    if (flags & (DISPATCH_PROPERTYPUT | DISPATCH_PROPERTYPUTREF)) {
        invoke.dp.cNamedArgs = 1;
        invoke.dp.rgdispidNamedArgs = (DISPID *)&dispatch_put_id;
    }
    invoke.dp.cArgs = params ? (UINT)strlen((const char *)params) : 0;
    if (invoke.dp.cArgs) {
        invoke.dp.rgvarg = MfcOperatorNew((size_t)invoke.dp.cArgs * sizeof(VARIANT));
        if (!invoke.dp.rgvarg) {
            va_end(invoke.arguments);
            AfxThrowMemoryException();
        }
        memset(invoke.dp.rgvarg, 0, (size_t)invoke.dp.cArgs * sizeof(VARIANT));
        const void *throw_info = NULL;
        MfcException *exception = mfc_call_guarded(driver_fill_arguments, &invoke, &throw_info);
        if (exception) {
            va_end(invoke.arguments);
            driver_free_arguments(&invoke);
            bool_converter_destroy(&invoke.converter);
            mfc_rethrow(exception, throw_info);
        }
    }
    va_end(invoke.arguments);

    EXCEPINFO info;
    memset(&info, 0, sizeof(info));
    UINT arg_error = UINT_MAX;
    VARIANT value;
    AfxVariantInit(&value);
    HRESULT result = driver->dispatch->lpVtbl->Invoke(driver->dispatch, id, &dispatch_null_guid, 0, flags, &invoke.dp,
                                                      result_type ? &value : NULL, &info, &arg_error);
    driver_free_arguments(&invoke);
    bool_converter_to_bools(&invoke.converter);
    bool_converter_destroy(&invoke.converter);
    if (FAILED(result)) {
        VariantClear(&value);
        if (result != DISP_E_EXCEPTION)
            AfxThrowOleException(result);
        if (info.pfnDeferredFillIn)
            info.pfnDeferredFillIn(&info);
        MfcOleDispatchException *exception = MfcOperatorNew(sizeof(*exception));
        if (!exception) {
            SysFreeString(info.bstrSource);
            SysFreeString(info.bstrDescription);
            SysFreeString(info.bstrHelpFile);
            AfxThrowMemoryException();
        }
        MfcOleDispatchExceptionConstruct(exception, NULL, 0, info.wCode);
        if (SysStringLen(info.bstrSource))
            AfxBSTR2CString(&exception->source, info.bstrSource);
        if (SysStringLen(info.bstrDescription))
            AfxBSTR2CString(&exception->description, info.bstrDescription);
        if (SysStringLen(info.bstrHelpFile))
            AfxBSTR2CString(&exception->help_file, info.bstrHelpFile);
        exception->help_context = info.dwHelpContext;
        exception->error = info.scode;
        SysFreeString(info.bstrSource);
        SysFreeString(info.bstrDescription);
        SysFreeString(info.bstrHelpFile);
        dispatch_throw(exception);
    }
    if (!result_type)
        return;
    if (result_type != VT_VARIANT) {
        result = VariantChangeType(&value, &value, 0, result_type);
        if (FAILED(result)) {
            VariantClear(&value);
            AfxThrowOleException(result);
        }
    }
    driver_store_result(result_type, result_out, &value);
}

void __cdecl MfcOleDispatchDriverInvokeHelper(MfcOleDispatchDriver *driver, DISPID id, WORD flags,
                                             VARTYPE result_type, void *result_out, const BYTE *params, ...) {
    va_list arguments;
    va_start(arguments, params);
    MfcOleDispatchDriverInvokeHelperV(driver, id, flags, result_type, result_out, params, arguments);
    va_end(arguments);
}

void MFC_THISCALL MfcOleDispatchDriverGetProperty(const MfcOleDispatchDriver *driver, DISPID id, VARTYPE type,
                                                 void *value) {
    MfcOleDispatchDriverInvokeHelper((MfcOleDispatchDriver *)driver, id, DISPATCH_PROPERTYGET, type, value, NULL);
}

// 傳址型別改成參數字串的傳址旗標；物件值以 PROPERTYPUTREF 設定。
void __cdecl MfcOleDispatchDriverSetProperty(MfcOleDispatchDriver *driver, DISPID id, VARTYPE type, ...) {
    const VARTYPE param = (type & VT_BYREF) ? (VARTYPE)((type & ~VT_BYREF) | dispatch_param_byref) : type;
    const BYTE params[2] = {(BYTE)param, 0};
    va_list arguments;
    va_start(arguments, type);
    MfcOleDispatchDriverInvokeHelperV(driver, id, param == VT_DISPATCH ? DISPATCH_PROPERTYPUTREF : DISPATCH_PROPERTYPUT,
                                      VT_EMPTY, NULL, params, arguments);
    va_end(arguments);
}
