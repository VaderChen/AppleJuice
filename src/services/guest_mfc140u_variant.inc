// COleVariant、COleSafeArray、COleCurrency、CLongBinary 與相關自由函式：VARIANT／SAFEARRAY／CY 的建立、指派、轉型、比較、
// 雜湊與 CArchive 序列化。資料一律交給 oleaut32 的服務處理；失敗的 HRESULT 經 AfxCheckError 轉成 MFC 例外
// （E_OUTOFMEMORY 為 CMemoryException，其餘為 COleException）。

typedef struct MfcOleSafeArray {
    VARIANT variant;
    DWORD element_size;
    DWORD dims;
} MfcOleSafeArray;
_Static_assert(sizeof(MfcOleSafeArray) == 24, "x86 COleSafeArray");

// CLongBinary：CObject 之後是 HGLOBAL 與資料長度。
typedef struct MfcLongBinary {
    const void *vtable;
    HGLOBAL data;
    SIZE_T length;
} MfcLongBinary;
_Static_assert(sizeof(MfcLongBinary) == 12, "x86 CLongBinary");

// ---- CLongBinary ----
// 建構只清空資料；解構釋放 HGLOBAL。AllocLongBinary 依需要配置或放大（不縮小）可移動記憶體並記錄長度。

void __attribute__((thiscall)) MfcLongBinaryDestruct(MfcLongBinary *binary);
static void *__attribute__((thiscall)) long_binary_destroy(MfcLongBinary *binary, UINT flags) {
    return object_delete(binary, flags, (MfcObjectDestructor)MfcLongBinaryDestruct, sizeof(*binary));
}
// CObject 的虛擬表：GetRuntimeClass、解構、Serialize、AssertValid、Dump（後三者沿用 CObject 預設）。
static const MfcSlot long_binary_vtable[] = {MFC_SLOT(MfcClassCLongBinary), MFC_SLOT(long_binary_destroy),
                                             MFC_SLOT(MfcDefault_ret_4), MFC_SLOT(MfcDefault_ret_0), MFC_SLOT(MfcDefault_ret_4)};

MfcLongBinary *__attribute__((thiscall)) MfcLongBinaryConstruct(MfcLongBinary *binary) {
    binary->vtable = long_binary_vtable;
    binary->data = NULL;
    binary->length = 0;
    return binary;
}

void __attribute__((thiscall)) MfcLongBinaryDestruct(MfcLongBinary *binary) {
    binary->vtable = long_binary_vtable;
    if (binary->data) {
        GlobalFree(binary->data);
        binary->data = NULL;
    }
}

void __cdecl MfcAllocLongBinary(MfcLongBinary *binary, DWORD length) {
    if (!binary->data) {
        if (length) {
            binary->data = GlobalAlloc(GMEM_MOVEABLE, length);
            if (!binary->data)
                AfxThrowMemoryException();
        }
    } else if (GlobalSize(binary->data) < length) {
        HGLOBAL grown = GlobalReAlloc(binary->data, length, GMEM_MOVEABLE);
        if (!grown)
            AfxThrowMemoryException();
        binary->data = grown;
    }
    binary->length = length;
}

enum { currency_valid = 0, currency_invalid = 1, currency_null = 2 };
enum { variant_ids_invalid_currency = 0xf098, variant_idp_parse_currency = 0xf119 };

#define VARIANT_CY_MIN ((LONGLONG)0x8000000000000000ull)
#define VARIANT_CY_MAX ((LONGLONG)0x7fffffffffffffffull)

void WINAPI AfxCheckError(SCODE code) {
    if (SUCCEEDED(code))
        return;
    if (code == E_OUTOFMEMORY)
        AfxThrowMemoryException();
    AfxThrowOleException(code);
}

void WINAPI AfxSafeArrayInit(MfcOleSafeArray *array) {
    if (array)
        memset(array, 0, sizeof(*array));
}

static BSTR variant_bstr(const WCHAR *text) {
    BSTR result = SysAllocString(text);
    if (!result)
        AfxThrowMemoryException();
    return result;
}

// 指派單一型別的值：型別不同時先釋放舊內容再改型別。
static void variant_retype(VARIANT *variant, VARTYPE type) {
    if (variant->vt == type)
        return;
    VariantClear(variant);
    variant->vt = type;
}

static void variant_set_text(VARIANT *variant, const WCHAR *text) {
    VariantClear(variant);
    variant->vt = VT_BSTR;
    variant->bstrVal = NULL;
    if (text)
        variant->bstrVal = variant_bstr(text);
}

// ---- COleVariant 建構 ----

VARIANT *__attribute__((thiscall)) MfcOleVariantConstructCopy(VARIANT *variant, const VARIANT *source) {
    AfxVariantInit(variant);
    AfxCheckError(VariantCopy(variant, (VARIANT *)source));
    return variant;
}

// Unicode 版的 VT_BSTRT 即 VT_BSTR，來源型別參數只有這一種意義。
VARIANT *__attribute__((thiscall)) MfcOleVariantConstructString(VARIANT *variant, const WCHAR *text, VARTYPE type) {
    (void)type;
    AfxVariantInit(variant);
    variant->vt = VT_BSTR;
    if (text)
        variant->bstrVal = variant_bstr(text);
    return variant;
}

VARIANT *__attribute__((thiscall)) MfcOleVariantConstructShort(VARIANT *variant, short value, VARTYPE type) {
    AfxVariantInit(variant);
    if (type == VT_BOOL) {
        variant->vt = VT_BOOL;
        variant->boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
    } else {
        variant->vt = VT_I2;
        variant->iVal = value;
    }
    return variant;
}

// 32 位元整數保留 VT_ERROR／VT_INT／VT_UINT／VT_HRESULT／VT_UI4，VT_BOOL 轉成布林值，其餘為 VT_I4。
VARIANT *__attribute__((thiscall)) MfcOleVariantConstructLong(VARIANT *variant, LONG value, VARTYPE type) {
    AfxVariantInit(variant);
    switch (type) {
    case VT_BOOL:
        variant->vt = VT_BOOL;
        variant->boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
        return variant;
    case VT_ERROR: case VT_INT: case VT_UINT: case VT_HRESULT: case VT_UI4:
        variant->vt = type;
        break;
    default:
        variant->vt = VT_I4;
        break;
    }
    variant->lVal = value;
    return variant;
}

static USHORT item_id_size(const BYTE *at) { return (USHORT)(at[0] | at[1] << 8); }

// ITEMIDLIST 以位元組陣列（VT_ARRAY|VT_UI1）保存，含結尾的空項目；配置失敗時保持 VT_EMPTY。
VARIANT *__attribute__((thiscall)) MfcOleVariantConstructItemIdList(VARIANT *variant, const void *list) {
    AfxVariantInit(variant);
    if (!list)
        return variant;
    UINT size = 0;
    for (const BYTE *at = list; item_id_size(at); at += item_id_size(at))
        size += item_id_size(at);
    size += sizeof(USHORT);
    SAFEARRAY *array = SafeArrayCreateVector(VT_UI1, 0, size);
    if (!array)
        return variant;
    memcpy(array->pvData, list, size);
    variant->vt = VT_ARRAY | VT_UI1;
    variant->parray = array;
    return variant;
}

// ---- COleVariant 成員 ----

void __attribute__((thiscall)) MfcOleVariantAttach(VARIANT *variant, VARIANT *source) {
    VariantClear(variant);
    memcpy(variant, source, sizeof(*variant));
    source->vt = VT_EMPTY;
}

// COleSafeArray::Detach 與 COleVariant::Detach 共用：交出內容後本身成為 VT_EMPTY。
VARIANT *__attribute__((thiscall)) MfcOleVariantDetach(VARIANT *variant, VARIANT *result) {
    memcpy(result, variant, sizeof(*result));
    variant->vt = VT_EMPTY;
    return result;
}

void __attribute__((thiscall)) MfcOleVariantChangeType(VARIANT *variant, VARTYPE type, VARIANT *source) {
    if (!source)
        source = variant;
    if (source == variant && variant->vt == type)
        return;
    AfxCheckError(VariantChangeType(variant, source, 0, type));
}

void __attribute__((thiscall)) MfcOleVariantSetString(VARIANT *variant, const WCHAR *text, VARTYPE type) {
    (void)type;
    variant_set_text(variant, text);
}

typedef struct VariantByteCopy {
    MfcArray *bytes;
    INT_PTR size;
    const void *data;
} VariantByteCopy;

static void variant_byte_copy(void *context) {
    VariantByteCopy *copy = context;
    MfcByteArraySetSize(copy->bytes, copy->size, -1);
    if (copy->size)
        memcpy(copy->bytes->data, copy->data, (size_t)copy->size);
}

// COleSafeArray::GetByteArray 與 COleVariant::GetByteArrayFromVariantArray 共用：一維陣列整段複製到
// CByteArray，其他維度得到空陣列；陣列在複製期間保持鎖定，擲出例外時也會解除。
void __attribute__((thiscall)) MfcOleVariantGetByteArray(VARIANT *variant, MfcArray *bytes) {
    SAFEARRAY *array = variant->parray;
    void *data = NULL;
    AfxCheckError(SafeArrayAccessData(array, &data));
    VariantByteCopy copy = {bytes, 0, data};
    if (SafeArrayGetDim(array) == 1) {
        LONG lower = 0, upper = -1;
        SafeArrayGetLBound(array, 1, &lower);
        SafeArrayGetUBound(array, 1, &upper);
        copy.size = (INT_PTR)(upper - lower + 1) * (INT_PTR)SafeArrayGetElemsize(array);
    }
    const void *info = NULL;
    MfcException *exception = mfc_call_guarded(variant_byte_copy, &copy, &info);
    SafeArrayUnaccessData(array);
    if (exception)
        mfc_rethrow(exception, info);
}

// ---- COleVariant 指派 ----

VARIANT *__attribute__((thiscall)) MfcOleVariantAssign(VARIANT *variant, const VARIANT *source) {
    if (variant != source)
        AfxCheckError(VariantCopy(variant, (VARIANT *)source));
    return variant;
}

VARIANT *__attribute__((thiscall)) MfcOleVariantAssignText(VARIANT *variant, const WCHAR *text) {
    variant_set_text(variant, text);
    return variant;
}

VARIANT *__attribute__((thiscall)) MfcOleVariantAssignString(VARIANT *variant, const MfcString *text) {
    VariantClear(variant);
    variant->vt = VT_BSTR;
    variant->bstrVal = NULL;
    variant->bstrVal = MfcStringAllocSysStringW(text);
    return variant;
}

VARIANT *__attribute__((thiscall)) MfcOleVariantAssignByte(VARIANT *variant, BYTE value) {
    variant_retype(variant, VT_UI1);
    variant->bVal = value;
    return variant;
}

// 目前為 VT_BOOL 時保持布林型別，只更新真假值。
VARIANT *__attribute__((thiscall)) MfcOleVariantAssignShort(VARIANT *variant, short value) {
    if (variant->vt == VT_BOOL) {
        variant->boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
        return variant;
    }
    variant_retype(variant, VT_I2);
    variant->iVal = value;
    return variant;
}

// 目前為 VT_BOOL 時只更新真假值；VT_ERROR 保留錯誤碼型別；其餘為 VT_I4。
VARIANT *__attribute__((thiscall)) MfcOleVariantAssignLong(VARIANT *variant, LONG value) {
    if (variant->vt == VT_BOOL) {
        variant->boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
        return variant;
    }
    if (variant->vt != VT_ERROR)
        variant_retype(variant, VT_I4);
    variant->lVal = value;
    return variant;
}

VARIANT *__attribute__((thiscall)) MfcOleVariantAssignFloat(VARIANT *variant, float value) {
    variant_retype(variant, VT_R4);
    variant->fltVal = value;
    return variant;
}

VARIANT *__attribute__((thiscall)) MfcOleVariantAssignDouble(VARIANT *variant, double value) {
    variant_retype(variant, VT_R8);
    variant->dblVal = value;
    return variant;
}

VARIANT *__attribute__((thiscall)) MfcOleVariantAssignLongLong(VARIANT *variant, LONGLONG value) {
    variant_retype(variant, VT_I8);
    variant->llVal = value;
    return variant;
}

VARIANT *__attribute__((thiscall)) MfcOleVariantAssignULongLong(VARIANT *variant, ULONGLONG value) {
    variant_retype(variant, VT_UI8);
    variant->ullVal = value;
    return variant;
}

VARIANT *__attribute__((thiscall)) MfcOleVariantAssignCurrency(VARIANT *variant, const MfcOleCurrency *value) {
    variant_retype(variant, VT_CY);
    variant->cyVal = value->value;
    return variant;
}

VARIANT *__attribute__((thiscall)) MfcOleVariantAssignDate(VARIANT *variant, const MfcOleDateTime *value) {
    variant_retype(variant, VT_DATE);
    variant->date = value->value;
    return variant;
}

// 把 VARIANT 準備成指定長度的一維 VT_UI1 陣列：已是一維位元組陣列時保留下限只調整長度，否則重新建立。
static void variant_byte_array(VARIANT *variant, DWORD size) {
    if (variant->vt == (VT_ARRAY | VT_UI1) && variant->parray && SafeArrayGetDim(variant->parray) == 1) {
        LONG lower, upper;
        AfxCheckError(SafeArrayGetLBound(variant->parray, 1, &lower));
        AfxCheckError(SafeArrayGetUBound(variant->parray, 1, &upper));
        if ((DWORD)(upper - lower + 1) != size) {
            SAFEARRAYBOUND bound = {size, lower};
            AfxCheckError(SafeArrayRedim(variant->parray, &bound));
        }
        return;
    }
    VariantClear(variant);
    SAFEARRAYBOUND bound = {size, 0};
    SAFEARRAY *array = SafeArrayCreate(VT_UI1, 1, &bound);
    if (!array)
        AfxThrowMemoryException();
    variant->vt = VT_ARRAY | VT_UI1;
    variant->parray = array;
}

VARIANT *__attribute__((thiscall)) MfcOleVariantAssignByteArray(VARIANT *variant, const MfcArray *bytes) {
    const DWORD size = (DWORD)bytes->size;
    variant_byte_array(variant, size);
    void *target = NULL;
    AfxCheckError(SafeArrayAccessData(variant->parray, &target));
    if (size)
        memcpy(target, bytes->data, size);
    AfxCheckError(SafeArrayUnaccessData(variant->parray));
    return variant;
}

VARIANT *__attribute__((thiscall)) MfcOleVariantAssignLongBinary(VARIANT *variant, const MfcLongBinary *binary) {
    if (binary->length > 0x7fffffff)
        AfxThrowMemoryException();
    const DWORD size = (DWORD)binary->length;
    variant_byte_array(variant, size);
    void *target = NULL;
    AfxCheckError(SafeArrayAccessData(variant->parray, &target));
    const void *data = size ? GlobalLock(binary->data) : NULL;
    if (size && !data) {
        SafeArrayUnaccessData(variant->parray);
        AfxThrowInvalidArgException();
    }
    if (size) {
        memcpy(target, data, size);
        GlobalUnlock(binary->data);
    }
    AfxCheckError(SafeArrayUnaccessData(variant->parray));
    return variant;
}

// ---- 比較 ----

static HRESULT safe_arrays_compare(SAFEARRAY *first, SAFEARRAY *second, BOOL *equal);

// 型別相同才可能相等；字串依位元組長度與內容、浮點依數值、DECIMAL 依 VarDecCmp、陣列依內容比較。
static HRESULT variants_compare(const VARIANT *first, const VARIANT *second, BOOL *equal) {
    *equal = FALSE;
    if (first == second) {
        *equal = TRUE;
        return S_OK;
    }
    if (first->vt != second->vt)
        return S_OK;
    switch (first->vt) {
    case VT_EMPTY: case VT_NULL:
        *equal = TRUE;
        break;
    case VT_I1: case VT_UI1:
        *equal = first->bVal == second->bVal;
        break;
    case VT_I2: case VT_UI2: case VT_BOOL:
        *equal = first->iVal == second->iVal;
        break;
    case VT_I4: case VT_UI4: case VT_INT: case VT_UINT: case VT_ERROR: case VT_DISPATCH: case VT_UNKNOWN:
        *equal = first->lVal == second->lVal;
        break;
    case VT_I8: case VT_UI8: case VT_CY:
        *equal = first->llVal == second->llVal;
        break;
    case VT_R4:
        *equal = first->fltVal == second->fltVal;
        break;
    case VT_R8: case VT_DATE:
        *equal = first->dblVal == second->dblVal;
        break;
    case VT_BSTR: {
        const UINT size = SysStringByteLen(first->bstrVal);
        *equal = size == SysStringByteLen(second->bstrVal) && (!size || !memcmp(first->bstrVal, second->bstrVal, size));
        break;
    }
    case VT_DECIMAL:
        *equal = VarDecCmp((DECIMAL *)&first->decVal, (DECIMAL *)&second->decVal) == VARCMP_EQ;
        break;
    default:
        if ((first->vt & (VT_ARRAY | VT_BYREF)) == VT_ARRAY)
            return safe_arrays_compare(first->parray, second->parray, equal);
        break;
    }
    return S_OK;
}

// 兩個 SAFEARRAY 的維度數、元素大小、元素種類與各維元素個數相同，且元素內容相同時才相等（各維下限不列入）。
// BSTR 與 VARIANT 元素依內容逐一比較，其餘以位元組比較；比較期間兩個陣列都保持鎖定。
static HRESULT safe_arrays_compare(SAFEARRAY *first, SAFEARRAY *second, BOOL *equal) {
    *equal = first == second;
    if (!first || !second || first == second)
        return S_OK;
    const UINT dims = SafeArrayGetDim(first);
    if (dims != SafeArrayGetDim(second))
        return S_OK;
    if (!dims) {
        *equal = TRUE;
        return S_OK;
    }
    const UINT size = SafeArrayGetElemsize(first);
    const USHORT kinds = FADF_BSTR | FADF_UNKNOWN | FADF_DISPATCH | FADF_VARIANT | FADF_RECORD;
    if (size != SafeArrayGetElemsize(second) || ((first->fFeatures ^ second->fFeatures) & kinds))
        return S_OK;
    ULONG count = 1;
    for (UINT dim = 0; dim < dims; ++dim) {
        if (first->rgsabound[dim].cElements != second->rgsabound[dim].cElements)
            return S_OK;
        count *= first->rgsabound[dim].cElements;
    }
    void *left = NULL, *right = NULL;
    HRESULT result = SafeArrayAccessData(first, &left);
    if (FAILED(result))
        return result;
    result = SafeArrayAccessData(second, &right);
    if (FAILED(result)) {
        SafeArrayUnaccessData(first);
        return result;
    }
    BOOL same = TRUE;
    if (first->fFeatures & FADF_BSTR) {
        for (ULONG at = 0; same && at < count; ++at) {
            const BSTR a = ((BSTR *)left)[at], b = ((BSTR *)right)[at];
            const UINT bytes = SysStringByteLen(a);
            same = bytes == SysStringByteLen(b) && (!bytes || !memcmp(a, b, bytes));
        }
    } else if (first->fFeatures & FADF_VARIANT) {
        for (ULONG at = 0; same && SUCCEEDED(result) && at < count; ++at)
            result = variants_compare((VARIANT *)left + at, (VARIANT *)right + at, &same);
    } else {
        same = !count || !memcmp(left, right, (size_t)count * size);
    }
    SafeArrayUnaccessData(second);
    SafeArrayUnaccessData(first);
    *equal = SUCCEEDED(result) && same;
    return result;
}

BOOL __attribute__((thiscall)) MfcOleVariantEqual(const VARIANT *variant, const VARIANT *other) {
    BOOL equal;
    AfxCheckError(variants_compare(variant, other, &equal));
    return equal;
}

// ---- COleSafeArray ----

static void safe_array_refresh(MfcOleSafeArray *array) {
    SAFEARRAY *data = array->variant.vt & VT_BYREF ? NULL : array->variant.parray;
    array->dims = data ? SafeArrayGetDim(data) : 0;
    array->element_size = data ? SafeArrayGetElemsize(data) : 0;
}

MfcOleSafeArray *__attribute__((thiscall)) MfcOleSafeArrayConstructArray(MfcOleSafeArray *array, const SAFEARRAY *source,
                                                                        VARTYPE type) {
    AfxSafeArrayInit(array);
    AfxCheckError(SafeArrayCopy((SAFEARRAY *)source, &array->variant.parray));
    array->variant.vt = (VARTYPE)(type | VT_ARRAY);
    safe_array_refresh(array);
    return array;
}

// operator=(VARIANT／COleVariant／COleSafeArray)：只接受陣列；複製後同步維度與元素大小。
MfcOleSafeArray *__attribute__((thiscall)) MfcOleSafeArrayAssign(MfcOleSafeArray *array, const VARIANT *source) {
    if (!(source->vt & VT_ARRAY))
        AfxThrowInvalidArgException();
    if (&array->variant != source)
        AfxCheckError(VariantCopy(&array->variant, (VARIANT *)source));
    safe_array_refresh(array);
    return array;
}

MfcOleSafeArray *__attribute__((thiscall)) MfcOleSafeArrayConstructVariant(MfcOleSafeArray *array, const VARIANT *source) {
    AfxSafeArrayInit(array);
    return MfcOleSafeArrayAssign(array, source);
}

void __attribute__((thiscall)) MfcOleSafeArrayAttach(MfcOleSafeArray *array, VARIANT *source) {
    if (!(source->vt & VT_ARRAY))
        AfxThrowInvalidArgException();
    VariantClear(&array->variant);
    memcpy(&array->variant, source, sizeof(VARIANT));
    source->vt = VT_EMPTY;
    safe_array_refresh(array);
}

BOOL __attribute__((thiscall)) MfcOleSafeArrayEqualArray(const MfcOleSafeArray *array, const SAFEARRAY *other) {
    BOOL equal;
    AfxCheckError(safe_arrays_compare(array->variant.parray, (SAFEARRAY *)other, &equal));
    return equal;
}

BOOL __attribute__((thiscall)) MfcOleSafeArrayEqualVariant(const MfcOleSafeArray *array, const VARIANT *other) {
    if (array->variant.vt != other->vt)
        return FALSE;
    BOOL equal;
    AfxCheckError(safe_arrays_compare(array->variant.parray, other->parray, &equal));
    return equal;
}

void __attribute__((thiscall)) MfcOleSafeArrayCreate(MfcOleSafeArray *array, VARTYPE type, DWORD dims,
                                                    SAFEARRAYBOUND *bounds) {
    if (!dims || !bounds || (type & (VT_ARRAY | VT_BYREF | VT_VECTOR)) || type == VT_EMPTY || type == VT_NULL)
        AfxThrowInvalidArgException();
    VariantClear(&array->variant);
    SAFEARRAY *created = SafeArrayCreate(type, (UINT)dims, bounds);
    if (!created)
        AfxThrowMemoryException();
    array->variant.parray = created;
    array->variant.vt = (VARTYPE)(type | VT_ARRAY);
    array->dims = dims;
    array->element_size = SafeArrayGetElemsize(created);
}

typedef struct SafeArrayCreateCall {
    MfcOleSafeArray *array;
    VARTYPE type;
    DWORD dims;
    SAFEARRAYBOUND *bounds;
} SafeArrayCreateCall;

static void safe_array_create_call(void *context) {
    SafeArrayCreateCall *call = context;
    MfcOleSafeArrayCreate(call->array, call->type, call->dims, call->bounds);
}

// Create(元素個數陣列)：各維下限為 0；暫存的界限表在擲出例外時也會釋放。
void __attribute__((thiscall)) MfcOleSafeArrayCreateCounts(MfcOleSafeArray *array, VARTYPE type, DWORD dims,
                                                          DWORD *elements) {
    if (!elements || !dims || dims > 0xffff)
        AfxThrowInvalidArgException();
    SAFEARRAYBOUND *bounds = HeapAlloc(GetProcessHeap(), 0, dims * sizeof(*bounds));
    if (!bounds)
        AfxThrowMemoryException();
    for (DWORD at = 0; at < dims; ++at) {
        bounds[at].cElements = elements[at];
        bounds[at].lLbound = 0;
    }
    SafeArrayCreateCall call = {array, type, dims, bounds};
    const void *info = NULL;
    MfcException *exception = mfc_call_guarded(safe_array_create_call, &call, &info);
    HeapFree(GetProcessHeap(), 0, bounds);
    if (exception)
        mfc_rethrow(exception, info);
}

void __attribute__((thiscall)) MfcOleSafeArrayAccessData(MfcOleSafeArray *array, void **data) {
    AfxCheckError(SafeArrayAccessData(array->variant.parray, data));
}

void __attribute__((thiscall)) MfcOleSafeArrayUnaccessData(MfcOleSafeArray *array) {
    AfxCheckError(SafeArrayUnaccessData(array->variant.parray));
}

// CreateOneDim：建立一維陣列並可整段複製初始資料（元素原樣複製，與 MFC 相同）。
void __attribute__((thiscall)) MfcOleSafeArrayCreateOneDim(MfcOleSafeArray *array, VARTYPE type, DWORD elements,
                                                          const void *source, LONG lower) {
    if (!elements)
        AfxThrowInvalidArgException();
    SAFEARRAYBOUND bound = {elements, lower};
    MfcOleSafeArrayCreate(array, type, 1, &bound);
    if (!source)
        return;
    const ULONGLONG bytes = (ULONGLONG)elements * SafeArrayGetElemsize(array->variant.parray);
    if (bytes > 0x7fffffff)
        AfxThrowInvalidArgException();
    void *data = NULL;
    MfcOleSafeArrayAccessData(array, &data);
    memcpy(data, source, (size_t)bytes);
    MfcOleSafeArrayUnaccessData(array);
}

void __attribute__((thiscall)) MfcOleSafeArrayAllocData(MfcOleSafeArray *array) {
    AfxCheckError(SafeArrayAllocData(array->variant.parray));
}

void __attribute__((thiscall)) MfcOleSafeArrayAllocDescriptor(MfcOleSafeArray *array, DWORD dims) {
    AfxCheckError(SafeArrayAllocDescriptor((UINT)dims, &array->variant.parray));
}

void __attribute__((thiscall)) MfcOleSafeArrayCopy(MfcOleSafeArray *array, SAFEARRAY **result) {
    AfxCheckError(SafeArrayCopy(array->variant.parray, result));
}

void __attribute__((thiscall)) MfcOleSafeArrayDestroy(MfcOleSafeArray *array) {
    AfxCheckError(SafeArrayDestroy(array->variant.parray));
    array->variant.vt = VT_EMPTY;
    array->variant.parray = NULL;
    array->dims = array->element_size = 0;
}

void __attribute__((thiscall)) MfcOleSafeArrayDestroyData(MfcOleSafeArray *array) {
    AfxCheckError(SafeArrayDestroyData(array->variant.parray));
}

void __attribute__((thiscall)) MfcOleSafeArrayDestroyDescriptor(MfcOleSafeArray *array) {
    AfxCheckError(SafeArrayDestroyDescriptor(array->variant.parray));
}

void __attribute__((thiscall)) MfcOleSafeArrayGetElement(MfcOleSafeArray *array, LONG *indices, void *element) {
    AfxCheckError(SafeArrayGetElement(array->variant.parray, indices, element));
}

void __attribute__((thiscall)) MfcOleSafeArrayPutElement(MfcOleSafeArray *array, LONG *indices, void *element) {
    AfxCheckError(SafeArrayPutElement(array->variant.parray, indices, element));
}

void __attribute__((thiscall)) MfcOleSafeArrayPtrOfIndex(MfcOleSafeArray *array, LONG *indices, void **element) {
    AfxCheckError(SafeArrayPtrOfIndex(array->variant.parray, indices, element));
}

void __attribute__((thiscall)) MfcOleSafeArrayGetLBound(MfcOleSafeArray *array, DWORD dim, LONG *bound) {
    AfxCheckError(SafeArrayGetLBound(array->variant.parray, (UINT)dim, bound));
}

void __attribute__((thiscall)) MfcOleSafeArrayGetUBound(MfcOleSafeArray *array, DWORD dim, LONG *bound) {
    AfxCheckError(SafeArrayGetUBound(array->variant.parray, (UINT)dim, bound));
}

void __attribute__((thiscall)) MfcOleSafeArrayLock(MfcOleSafeArray *array) {
    AfxCheckError(SafeArrayLock(array->variant.parray));
}

void __attribute__((thiscall)) MfcOleSafeArrayUnlock(MfcOleSafeArray *array) {
    AfxCheckError(SafeArrayUnlock(array->variant.parray));
}

void __attribute__((thiscall)) MfcOleSafeArrayRedim(MfcOleSafeArray *array, SAFEARRAYBOUND *bound) {
    AfxCheckError(SafeArrayRedim(array->variant.parray, bound));
}

DWORD __attribute__((thiscall)) MfcOleSafeArrayGetOneDimSize(MfcOleSafeArray *array) {
    if (SafeArrayGetDim(array->variant.parray) != 1)
        AfxThrowInvalidArgException();
    LONG upper, lower;
    MfcOleSafeArrayGetUBound(array, 1, &upper);
    MfcOleSafeArrayGetLBound(array, 1, &lower);
    return (DWORD)(upper - lower + 1);
}

// ResizeOneDim：一維陣列改為指定元素個數，下限設為 0。
void __attribute__((thiscall)) MfcOleSafeArrayResizeOneDim(MfcOleSafeArray *array, DWORD elements) {
    if (SafeArrayGetDim(array->variant.parray) != 1)
        AfxThrowInvalidArgException();
    SAFEARRAYBOUND bound = {elements, 0};
    MfcOleSafeArrayRedim(array, &bound);
}

// ---- COleCurrency ----

static MfcOleCurrency *currency_result(MfcOleCurrency *result, LONGLONG value, int status) {
    result->value.int64 = value;
    result->status = status;
    return result;
}

void __attribute__((thiscall)) MfcOleCurrencySetCurrency(MfcOleCurrency *currency, LONG units, LONG fraction) {
    currency_result(currency, (LONGLONG)units * 10000 + fraction, currency_valid);
}

MfcOleCurrency *__attribute__((thiscall)) MfcOleCurrencyConstruct(MfcOleCurrency *currency, LONG units, LONG fraction) {
    MfcOleCurrencySetCurrency(currency, units, fraction);
    return currency;
}

MfcOleCurrency *__attribute__((thiscall)) MfcOleCurrencyAssign(MfcOleCurrency *currency, const MfcOleCurrency *other) {
    return currency_result(currency, other->value.int64, other->status);
}

MfcOleCurrency *__attribute__((thiscall)) MfcOleCurrencyAssignCy(MfcOleCurrency *currency, CY value) {
    return currency_result(currency, value.int64, currency_valid);
}

// VARIANT 先轉成 VT_CY；記憶體不足擲出例外，其他無法轉換的值成為無效的 0。
MfcOleCurrency *__attribute__((thiscall)) MfcOleCurrencyAssignVariant(MfcOleCurrency *currency, const VARIANT *source) {
    if (source->vt == VT_CY)
        return currency_result(currency, source->cyVal.int64, currency_valid);
    VARIANT converted;
    VariantInit(&converted);
    const HRESULT result = VariantChangeType(&converted, (VARIANT *)source, 0, VT_CY);
    if (result == E_OUTOFMEMORY)
        AfxThrowMemoryException();
    if (FAILED(result))
        return currency_result(currency, 0, currency_invalid);
    currency_result(currency, converted.cyVal.int64, currency_valid);
    VariantClear(&converted);
    return currency;
}

static int currency_pair_status(const MfcOleCurrency *first, const MfcOleCurrency *second) {
    if (first->status == currency_null || second->status == currency_null)
        return currency_null;
    if (first->status == currency_invalid || second->status == currency_invalid)
        return currency_invalid;
    return currency_valid;
}

// operator+／operator-：任一方為 null 時結果為 null、任一方無效時結果無效；有號溢位保留環繞值並標為無效。
MfcOleCurrency *__attribute__((thiscall)) MfcOleCurrencyAdd(const MfcOleCurrency *currency, MfcOleCurrency *result,
                                                           const MfcOleCurrency *other) {
    const int status = currency_pair_status(currency, other);
    if (status != currency_valid)
        return currency_result(result, 0, status);
    const LONGLONG first = currency->value.int64, second = other->value.int64;
    const LONGLONG sum = (LONGLONG)((ULONGLONG)first + (ULONGLONG)second);
    const BOOL overflow = (first < 0) == (second < 0) && (sum < 0) != (first < 0);
    return currency_result(result, sum, overflow ? currency_invalid : currency_valid);
}

MfcOleCurrency *__attribute__((thiscall)) MfcOleCurrencySubtract(const MfcOleCurrency *currency, MfcOleCurrency *result,
                                                                const MfcOleCurrency *other) {
    const int status = currency_pair_status(currency, other);
    if (status != currency_valid)
        return currency_result(result, 0, status);
    const LONGLONG first = currency->value.int64, second = other->value.int64;
    const LONGLONG difference = (LONGLONG)((ULONGLONG)first - (ULONGLONG)second);
    const BOOL overflow = (first < 0) != (second < 0) && (difference < 0) != (first < 0);
    return currency_result(result, difference, overflow ? currency_invalid : currency_valid);
}

// 單元負號：最小值取負會溢位，數值不變並標為無效；非有效值原樣傳回。
MfcOleCurrency *__attribute__((thiscall)) MfcOleCurrencyNegate(const MfcOleCurrency *currency, MfcOleCurrency *result) {
    LONGLONG value = currency->value.int64;
    int status = currency->status;
    if (status == currency_valid) {
        if (value == VARIANT_CY_MIN)
            status = currency_invalid;
        else
            value = -value;
    }
    return currency_result(result, value, status);
}

static ULONGLONG currency_magnitude(LONGLONG value) { return value < 0 ? 0 - (ULONGLONG)value : (ULONGLONG)value; }

// operator*(long)：以絕對值計算 64×32 位元乘積並檢查溢位；溢位時依結果正負夾到極值並標為無效。
MfcOleCurrency *__attribute__((thiscall)) MfcOleCurrencyMultiply(const MfcOleCurrency *currency, MfcOleCurrency *result,
                                                                LONG operand) {
    const LONGLONG value = currency->value.int64;
    if (currency->status != currency_valid)
        return currency_result(result, value, currency->status);
    if (!value || !operand)
        return currency_result(result, 0, currency_valid);
    const BOOL negative = (value < 0) != (operand < 0);
    const ULONGLONG magnitude = currency_magnitude(value);
    const DWORD factor = (DWORD)currency_magnitude(operand);
    const ULONGLONG high = (ULONGLONG)(DWORD)(magnitude >> 32) * factor;
    const ULONGLONG low = (ULONGLONG)(DWORD)magnitude * factor;
    BOOL overflow = (high >> 32) != 0;
    ULONGLONG product = 0;
    if (!overflow) {
        product = (high << 32) + low;
        overflow = product < low || product > (negative ? 0x8000000000000000ull : 0x7fffffffffffffffull);
    }
    if (overflow)
        return currency_result(result, negative ? VARIANT_CY_MIN : VARIANT_CY_MAX, currency_invalid);
    return currency_result(result, negative ? (LONGLONG)(0 - product) : (LONGLONG)product, currency_valid);
}

// 64 位元無號數除以 32 位元除數：高位先除，餘數與低位再以 divl 長除（不依賴 libgcc 的 64 位元除法）。
static ULONGLONG currency_divide_magnitude(ULONGLONG value, DWORD divisor) {
    const DWORD high = (DWORD)(value >> 32);
    DWORD low = (DWORD)value, remainder = high % divisor;
    const DWORD quotient_high = high / divisor;
    __asm__("divl %2" : "+a"(low), "+d"(remainder) : "rm"(divisor) : "cc");
    return (ULONGLONG)quotient_high << 32 | low;
}

// operator/(long)：除以 0 得到無效的最小值，最小值除以 -1 得到無效的最大值，其餘向 0 截斷。
MfcOleCurrency *__attribute__((thiscall)) MfcOleCurrencyDivide(const MfcOleCurrency *currency, MfcOleCurrency *result,
                                                              LONG operand) {
    const LONGLONG value = currency->value.int64;
    if (currency->status != currency_valid)
        return currency_result(result, value, currency->status);
    if (!operand)
        return currency_result(result, VARIANT_CY_MIN, currency_invalid);
    if (operand == -1 && value == VARIANT_CY_MIN)
        return currency_result(result, VARIANT_CY_MAX, currency_invalid);
    const BOOL negative = (value < 0) != (operand < 0);
    const ULONGLONG quotient = currency_divide_magnitude(currency_magnitude(value), (DWORD)currency_magnitude(operand));
    return currency_result(result, negative ? (LONGLONG)(0 - quotient) : (LONGLONG)quotient, currency_valid);
}

BOOL __attribute__((thiscall)) MfcOleCurrencyLess(const MfcOleCurrency *currency, const MfcOleCurrency *other) {
    return currency->value.int64 < other->value.int64;
}

BOOL __attribute__((thiscall)) MfcOleCurrencyLessEqual(const MfcOleCurrency *currency, const MfcOleCurrency *other) {
    return currency->value.int64 <= other->value.int64;
}

BOOL __attribute__((thiscall)) MfcOleCurrencyGreater(const MfcOleCurrency *currency, const MfcOleCurrency *other) {
    return currency->value.int64 > other->value.int64;
}

BOOL __attribute__((thiscall)) MfcOleCurrencyGreaterEqual(const MfcOleCurrency *currency, const MfcOleCurrency *other) {
    return currency->value.int64 >= other->value.int64;
}

// Format：null 為空字串，無效值為資源字串（缺資源時擲出 CInvalidArgException），有效值依地區設定格式化。
MfcString *__attribute__((thiscall)) MfcOleCurrencyFormat(const MfcOleCurrency *currency, MfcString *result, DWORD flags,
                                                         LCID locale) {
    if (currency->status == currency_null)
        return MfcStringInit(result);
    if (currency->status == currency_invalid) {
        MfcStringInit(result);
        if (!string_load_resource(result, variant_ids_invalid_currency)) {
            MfcStringDestroy(result);
            AfxThrowInvalidArgException();
        }
        return result;
    }
    BSTR text = NULL;
    AfxCheckError(VarBstrFromCy(currency->value, locale, flags, &text));
    MfcStringInitPointerW(result, text);
    SysFreeString(text);
    return result;
}

// ParseCurrency：成功時為有效值；格式不符為無效的 0、超出範圍為無效的最小值並回傳 FALSE；
// 記憶體不足與其他錯誤擲出例外。
BOOL __attribute__((thiscall)) MfcOleCurrencyParseCurrency(MfcOleCurrency *currency, const WCHAR *text, DWORD flags,
                                                          LCID locale) {
    CY value;
    const HRESULT result = VarCyFromStr((OLECHAR *)(text ? text : L""), locale, flags, &value);
    if (SUCCEEDED(result)) {
        currency_result(currency, value.int64, currency_valid);
        return TRUE;
    }
    if (result == DISP_E_TYPEMISMATCH) {
        currency_result(currency, 0, currency_invalid);
        return FALSE;
    }
    if (result == DISP_E_OVERFLOW) {
        currency_result(currency, VARIANT_CY_MIN, currency_invalid);
        return FALSE;
    }
    AfxCheckError(result);
    return FALSE;
}

static void parse_currency_text(void *context) {
    MfcParsedText *call = context;
    read_window_text(call->control, &call->text);
    call->result = MfcOleCurrencyParseCurrency(call->value, call->text.characters, 0, LANG_USER_DEFAULT) ? S_OK : S_FALSE;
}

void WINAPI MfcDdxTextCurrency(MfcDataExchange *exchange, int id, MfcOleCurrency *value) {
    const HWND control = MfcDataExchangePrepareCtrl(exchange, id);
    exchange->edit_last_control = TRUE;
    if (exchange->save) {
        if (parse_window_text(control, value, parse_currency_text) != S_OK)
            fail_with_prompt(exchange, variant_idp_parse_currency);
        return;
    }
    MfcString text;
    MfcOleCurrencyFormat(value, &text, 0, LANG_USER_DEFAULT);
    AfxSetWindowText(control, text.characters);
    MfcStringDestroy(&text);
}

// ---- CArchive 序列化 ----
// 格式：VARTYPE（WORD）之後接型別資料；陣列、傳址與其他型別只寫型別。字串為位元組長度加內容，
// 物件為 CLSID 加 IPersistStream（或 IPersistStreamInit）的保存內容。

static void archive_ensure_read(MfcArchive *archive, void *buffer, UINT count) {
    if (MfcArchiveRead(archive, buffer, count) != count)
        AfxThrowArchiveException(archive_end_of_file, NULL);
}

typedef struct VariantPersistCall {
    MfcArchive *archive;
    IPersistStream *persist;
} VariantPersistCall;

static IPersistStream *variant_persist(IUnknown *object) {
    IPersistStream *persist = NULL;
    HRESULT result = object->lpVtbl->QueryInterface(object, &IID_IPersistStream, (void **)&persist);
    if (FAILED(result))
        result = object->lpVtbl->QueryInterface(object, &IID_IPersistStreamInit, (void **)&persist);
    if (FAILED(result))
        persist = NULL;
    AfxCheckError(result);
    return persist;
}

static void variant_save_object(void *context) {
    VariantPersistCall *call = context;
    CLSID clsid;
    AfxCheckError(call->persist->lpVtbl->GetClassID(call->persist, &clsid));
    archive_store_dword(call->archive, clsid.Data1);
    archive_store_word(call->archive, clsid.Data2);
    archive_store_word(call->archive, clsid.Data3);
    MfcArchiveWrite(call->archive, clsid.Data4, sizeof(clsid.Data4));
    MfcArchiveStream stream;
    archive_stream_init(&stream, call->archive);
    AfxCheckError(call->persist->lpVtbl->Save(call->persist, &stream.stream, TRUE));
}

static void variant_store_object(MfcArchive *archive, IUnknown *object) {
    if (!object)
        AfxThrowOleException(E_POINTER);
    VariantPersistCall call = {archive, variant_persist(object)};
    const void *info = NULL;
    MfcException *exception = mfc_call_guarded(variant_save_object, &call, &info);
    call.persist->lpVtbl->Release(call.persist);
    if (exception)
        mfc_rethrow(exception, info);
}

static void variant_store(MfcArchive *archive, const VARIANT *variant) {
    archive_store_word(archive, variant->vt);
    if (variant->vt & (VT_ARRAY | VT_BYREF))
        return;
    switch (variant->vt) {
    case VT_I1: case VT_UI1:
        archive_store(archive, &variant->bVal, sizeof(variant->bVal));
        break;
    case VT_I2: case VT_UI2: case VT_BOOL:
        archive_store_word(archive, (WORD)variant->iVal);
        break;
    case VT_I4: case VT_UI4: case VT_ERROR:
        archive_store_dword(archive, (DWORD)variant->lVal);
        break;
    case VT_I8: case VT_UI8:
        archive_store(archive, &variant->llVal, sizeof(variant->llVal));
        break;
    case VT_CY:
        archive_store_dword(archive, variant->cyVal.Lo);
        archive_store_dword(archive, (DWORD)variant->cyVal.Hi);
        break;
    case VT_R4:
        archive_store(archive, &variant->fltVal, sizeof(variant->fltVal));
        break;
    case VT_R8: case VT_DATE:
        archive_store(archive, &variant->dblVal, sizeof(variant->dblVal));
        break;
    case VT_BSTR: {
        const DWORD size = SysStringByteLen(variant->bstrVal);
        archive_store_dword(archive, size);
        if (size)
            MfcArchiveWrite(archive, variant->bstrVal, size);
        break;
    }
    case VT_DISPATCH: case VT_UNKNOWN:
        variant_store_object(archive, variant->punkVal);
        break;
    default:
        break;
    }
}

typedef struct VariantStoreCall {
    MfcArchive *archive;
    const VARIANT *variant;
} VariantStoreCall;

static void variant_store_call(void *context) {
    VariantStoreCall *call = context;
    variant_store(call->archive, call->variant);
}

// operator<<(CArchive&, COleVariant)：參數以值傳遞，由本函式負責釋放（含擲出例外時）。
MfcArchive *WINAPI MfcArchiveStoreOleVariant(MfcArchive *archive, VARIANT variant) {
    VariantStoreCall call = {archive, &variant};
    const void *info = NULL;
    MfcException *exception = mfc_call_guarded(variant_store_call, &call, &info);
    VariantClear(&variant);
    if (exception)
        mfc_rethrow(exception, info);
    return archive;
}

typedef struct VariantLoadObjectCall {
    MfcArchive *archive;
    VARIANT *variant;
    IPersistStream *persist;
} VariantLoadObjectCall;

static void variant_load_object_state(void *context) {
    VariantLoadObjectCall *call = context;
    call->persist = variant_persist(call->variant->punkVal);
    MfcArchiveStream stream;
    archive_stream_init(&stream, call->archive);
    AfxCheckError(call->persist->lpVtbl->Load(call->persist, &stream.stream));
}

static void variant_drop_object(VARIANT *variant) {
    IUnknown *object = variant->punkVal;
    variant->punkVal = NULL;
    variant->vt = VT_EMPTY;
    if (object)
        object->lpVtbl->Release(object);
}

// 依 CLSID 建立物件（先試全部執行環境，參數無效時改用本機伺服器），再由封存載入其狀態；
// 失敗時釋放已建立的物件，VARIANT 回到 VT_EMPTY。
static void variant_load_object(MfcArchive *archive, VARIANT *variant) {
    CLSID clsid;
    clsid.Data1 = archive_load_dword(archive);
    clsid.Data2 = archive_load_word(archive);
    clsid.Data3 = archive_load_word(archive);
    archive_ensure_read(archive, clsid.Data4, sizeof(clsid.Data4));
    const IID *iid = variant->vt == VT_UNKNOWN ? &IID_IUnknown : &IID_IDispatch;
    HRESULT result = CoCreateInstance(&clsid, NULL, CLSCTX_ALL, iid, (void **)&variant->punkVal);
    if (result == E_INVALIDARG)
        result = CoCreateInstance(&clsid, NULL, CLSCTX_INPROC_SERVER | CLSCTX_INPROC_HANDLER | CLSCTX_LOCAL_SERVER, iid,
                                  (void **)&variant->punkVal);
    if (FAILED(result)) {
        variant->punkVal = NULL;
        variant->vt = VT_EMPTY;
        AfxCheckError(result);
    }
    VariantLoadObjectCall call = {archive, variant, NULL};
    const void *info = NULL;
    MfcException *exception = mfc_call_guarded(variant_load_object_state, &call, &info);
    if (call.persist)
        call.persist->lpVtbl->Release(call.persist);
    if (exception) {
        variant_drop_object(variant);
        mfc_rethrow(exception, info);
    }
}

// operator>>(CArchive&, COleVariant&)：先釋放舊內容並清空，型別讀入後才讀資料，
// 中途擲出例外時 VARIANT 仍是可安全釋放的狀態。
MfcArchive *WINAPI MfcArchiveLoadOleVariant(MfcArchive *archive, VARIANT *variant) {
    VariantClear(variant);
    AfxVariantInit(variant);
    const VARTYPE type = archive_load_word(archive);
    variant->vt = type;
    if (type & (VT_ARRAY | VT_BYREF))
        return archive;
    switch (type) {
    case VT_I1: case VT_UI1:
        archive_load(archive, &variant->bVal, sizeof(variant->bVal));
        break;
    case VT_I2: case VT_UI2: case VT_BOOL:
        variant->iVal = (SHORT)archive_load_word(archive);
        break;
    case VT_I4: case VT_UI4: case VT_ERROR:
        variant->lVal = (LONG)archive_load_dword(archive);
        break;
    case VT_I8: case VT_UI8:
        archive_load(archive, &variant->llVal, sizeof(variant->llVal));
        break;
    case VT_CY:
        variant->cyVal.Lo = archive_load_dword(archive);
        variant->cyVal.Hi = (LONG)archive_load_dword(archive);
        break;
    case VT_R4:
        archive_load(archive, &variant->fltVal, sizeof(variant->fltVal));
        break;
    case VT_R8: case VT_DATE:
        archive_load(archive, &variant->dblVal, sizeof(variant->dblVal));
        break;
    case VT_BSTR: {
        const DWORD size = archive_load_dword(archive);
        if (!size)
            break;
        BSTR text = SysAllocStringByteLen(NULL, size);
        if (!text) {
            variant->vt = VT_EMPTY;
            AfxThrowMemoryException();
        }
        variant->bstrVal = text;
        archive_ensure_read(archive, text, size);
        break;
    }
    case VT_DISPATCH: case VT_UNKNOWN:
        variant_load_object(archive, variant);
        break;
    default:
        break;
    }
    return archive;
}

// ---- 範本輔助：SerializeElements、CopyElements 與 HashKey ----

void WINAPI MfcSerializeElementsOleVariant(MfcArchive *archive, VARIANT *elements, INT_PTR count) {
    if (count > 0 && !elements)
        AfxThrowInvalidArgException();
    const BOOL loading = archive_loading(archive);
    for (INT_PTR at = 0; at < count; ++at) {
        if (loading)
            MfcArchiveLoadOleVariant(archive, elements + at);
        else
            variant_store(archive, elements + at);
    }
}

void WINAPI MfcCopyElementsOleVariant(VARIANT *target, const VARIANT *source, INT_PTR count) {
    if (count <= 0)
        return;
    if (!target || !source)
        AfxThrowInvalidArgException();
    for (INT_PTR at = 0; at < count; ++at)
        MfcOleVariantAssign(target + at, source + at);
}

// 整數雜湊：以 Schrage 法計算 16807 × key mod (2^31 − 1)，負值補回模數。
static UINT hash_key_long(LONG key) {
    const LONG quotient = key / 127773, remainder = key % 127773;
    LONG value = 16807 * remainder - 2836 * quotient;
    if (value < 0)
        value += 2147483647;
    return (UINT)value;
}

// 浮點雜湊：縮小 16 倍後取整數部分；超出 32 位元範圍與 NaN 一律為同一個值。
static UINT hash_key_real(double value) {
    const double scaled = value * 0.0625;
    if (!(scaled > -2147483649.0 && scaled < 2147483648.0))
        return 0x80000000u;
    return (UINT)(LONG)scaled;
}

// HashKey<const VARIANT&>：與 operator== 一致，相等的值必定有相同雜湊；DECIMAL 等無法正規化的型別為 0。
UINT WINAPI MfcHashKeyVariant(const VARIANT *key) {
    switch (key->vt) {
    case VT_I1: case VT_UI1:
        return hash_key_long(key->bVal);
    case VT_I2: case VT_BOOL:
        return hash_key_long(key->iVal);
    case VT_UI2:
        return hash_key_long(key->uiVal);
    case VT_I4: case VT_UI4: case VT_INT: case VT_UINT: case VT_ERROR: case VT_DISPATCH: case VT_UNKNOWN:
        return hash_key_long(key->lVal);
    case VT_I8: case VT_UI8: case VT_CY:
        return hash_key_long((LONG)((DWORD)key->ullVal ^ (DWORD)(key->ullVal >> 32)));
    case VT_R4:
        return hash_key_real(key->fltVal);
    case VT_R8: case VT_DATE:
        return hash_key_real(key->dblVal);
    case VT_BSTR:
        return key->bstrVal ? MfcHashKeyString(key->bstrVal) : 0;
    default:
        return 0;
    }
}

UINT WINAPI MfcHashKeyAnsiString(const char *key) {
    if (!key)
        AfxThrowInvalidArgException();
    return hash_sampled(key, FALSE);
}

// HashKey<CComBSTR>：CComBSTR 以值傳遞，雜湊後由本函式釋放；NULL 視為空字串。
UINT WINAPI MfcHashKeyComBstr(BSTR key) {
    const UINT hash = key ? hash_sampled(key, TRUE) : 0x811c9dc5u;
    SysFreeString(key);
    return hash;
}
