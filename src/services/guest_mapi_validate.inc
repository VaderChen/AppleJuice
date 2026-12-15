/* MAPI 方法參數驗證（mapi32 __ValidateParameters、__CPPValidateParameters、HrValidateParameters）。
   三者都取得呼叫端參數區的位址，參數依呼叫慣例逐槽排列：每槽為指標寬度，Win32 上 8 位元組的值型參數
   （LARGE_INTEGER／ULARGE_INTEGER）占兩槽（與 mapival.h 的 ArgSize 相同）。
   - __ValidateParameters 的指標指向 This 槽，先驗證 This 物件再驗證其後參數；
   - __CPPValidateParameters 與 HrValidateParameters 的指標指向 This 之後的第一個參數（mapival.h 的 MakeArray 不含 This）。
   參數種類由 guest_mapi_validate_table.inc 依 mingw 標頭產生，檢查方式依 mapival.h 的 FBad* 巨集：
   x 值　q 8 位元組值　g/G IID（必填／可省）　h 前一參數個數的 IID 陣列　l/L ULONG 輸出（必填／可省）
   w/W 指標寬度輸出（必填／可省）　O 可省 ULARGE_INTEGER 輸出　S STATSTG 輸出　t/T 屬性標籤陣列（可省／必填）
   v 前一參數個數的 SPropValue 陣列　b 前一參數位元組數的緩衝區　e/E ENTRYLIST（可省／必填）　R/Q 限制條件（可省／必填）
   o 排序集合　a ADRLIST　f FlagList　s 可省字串　n 單一 NOTIFICATION　N 前一參數個數的 NOTIFICATION 陣列
   u/U 介面指標（必填／可省）　z 物件指標　P 屬性標籤陣列指標（輸入輸出）　m 前一參數個數的 MAPINAMEID 指標陣列
   B/Y 下一參數位元組數的可寫／可讀緩衝區。
   驗證失敗傳回 MAPI_E_INVALID_PARAMETER，未知的方法編號亦同。
   mapival.h 的 METHODS 列舉（IStream_Read 等）與 shlwapi.h 的同名函式衝突，不包含該標頭：方法編號以 int 傳遞，
   mapi32 的 FBad* 驗證函式依 mapival.h 的原型在此宣告（由 mapi32 匯入）。 */
#include "guest_mapi_validate_table.inc"
STDAPI_(ULONG) FBadRestriction(LPSRestriction lpres);
STDAPI_(ULONG) FBadSortOrderSet(LPSSortOrderSet lpsos);
STDAPI_(WINBOOL) FBadRowSet(LPSRowSet lpRowSet);
STDAPI_(WINBOOL) FBadRglpNameID(LPMAPINAMEID *lppNameId, ULONG cNames);
STDAPI_(WINBOOL) FBadEntryList(LPENTRYLIST lpEntryList);

static BOOL validate_bad_unknown(const void *object)
{
    if (!object || IsBadReadPtr(object, sizeof(void *))) return TRUE;
    const IUnknownVtbl *const *vtable = object;
    if (!*vtable || IsBadReadPtr(*vtable, 3 * sizeof(void *))) return TRUE;
    return IsBadCodePtr((FARPROC)(void *)(*vtable)->QueryInterface);
}

static BOOL validate_bad_array(const void *data, ULONG count, ULONG width, BOOL write)
{
    ULONG bytes;
    if (!count) return FALSE;
    if (!data || !product(count, width, &bytes)) return TRUE;
    return write ? IsBadWritePtr((void *)data, bytes) : IsBadReadPtr(data, bytes);
}

/* 依 FBadGetProps：先讀 cValues，再讀 cValues+1 個 ULONG */
static BOOL validate_bad_tags(const SPropTagArray *tags)
{
    if (IsBadReadPtr(tags, sizeof(ULONG))) return TRUE;
    ULONG count = tags->cValues;
    return count == UINT32_MAX || validate_bad_array(tags, count + 1, sizeof(ULONG), FALSE);
}

static unsigned validate_slots(char kind)
{
    return kind == 'q' && sizeof(void *) == 4 ? 2 : 1;
}

static HRESULT validate_arguments(int method, const uintptr_t *slots)
{
    if (method < 0 || method >= MAPI_VALIDATE_METHODS) return MAPI_E_INVALID_PARAMETER;
    const char *kinds = validate_kinds[method];
    unsigned total = 0;
    for (const char *k = kinds; *k; ++k) total += validate_slots(*k);
    if (total && (!slots || IsBadReadPtr(slots, total * sizeof(*slots)))) return MAPI_E_INVALID_PARAMETER;
    ULONG previous = 0;
    unsigned at = 0;
    for (const char *k = kinds; *k; at += validate_slots(*k), ++k) {
        const uintptr_t raw = slots[at];
        const void *p = (const void *)raw;
        BOOL bad = FALSE;
        switch (*k) {
        case 'x': break;
        case 'q': break;
        case 'g': bad = !p || IsBadReadPtr(p, sizeof(IID)); break;
        case 'G': bad = p && IsBadReadPtr(p, sizeof(IID)); break;
        case 'h': bad = validate_bad_array(p, previous, sizeof(IID), FALSE); break;
        case 'l': bad = !p || IsBadWritePtr((void *)p, sizeof(ULONG)); break;
        case 'L': bad = p && IsBadWritePtr((void *)p, sizeof(ULONG)); break;
        case 'w': bad = !p || IsBadWritePtr((void *)p, sizeof(void *)); break;
        case 'W': bad = p && IsBadWritePtr((void *)p, sizeof(void *)); break;
        case 'O': bad = p && IsBadWritePtr((void *)p, sizeof(ULARGE_INTEGER)); break;
        case 'S': bad = !p || IsBadWritePtr((void *)p, sizeof(STATSTG)); break;
        case 't': bad = p && validate_bad_tags(p); break;
        case 'T': bad = !p || validate_bad_tags(p); break;
        case 'v': bad = previous && (previous > INT32_MAX || FAILED(ScCountProps((int)previous, (LPSPropValue)p, NULL))); break;
        case 'b': bad = validate_bad_array(p, previous, 1, FALSE); break;
        case 'e': bad = p && FBadEntryList((LPENTRYLIST)p); break;
        case 'E': bad = !p || FBadEntryList((LPENTRYLIST)p); break;
        case 'R': bad = p && FBadRestriction((LPSRestriction)p); break;
        case 'Q': bad = !p || FBadRestriction((LPSRestriction)p); break;
        case 'o': bad = !p || FBadSortOrderSet((LPSSortOrderSet)p); break;
        case 'a': bad = !p || FBadRowSet((LPSRowSet)p); break; /* ADRLIST 與 SRowSet 版面相同（FBadAdrList） */
        case 'f':
            if (!p || IsBadReadPtr(p, sizeof(ULONG))) bad = TRUE;
            else bad = ((const FlagList *)p)->cFlags == UINT32_MAX ||
                       validate_bad_array(p, ((const FlagList *)p)->cFlags + 1, sizeof(ULONG), FALSE);
            break;
        case 's': bad = p && IsBadStringPtrA(p, (UINT_PTR)-1); break;
        case 'n': bad = !p || IsBadReadPtr(p, sizeof(NOTIFICATION)); break;
        case 'N': bad = validate_bad_array(p, previous, sizeof(NOTIFICATION), FALSE); break;
        case 'u': bad = validate_bad_unknown(p); break;
        case 'U': bad = p && validate_bad_unknown(p); break;
        case 'z': bad = !p || IsBadReadPtr(p, sizeof(void *)); break;
        case 'P':
            if (!p || IsBadReadPtr(p, sizeof(LPSPropTagArray))) bad = TRUE;
            else if (*(LPSPropTagArray const *)p) bad = validate_bad_tags(*(LPSPropTagArray const *)p);
            break;
        case 'm': bad = previous && FBadRglpNameID((LPMAPINAMEID *)p, previous); break;
        case 'B': case 'Y': {
            /* 緩衝區長度在下一個參數（IStream::Read／Write） */
            const ULONG size = (ULONG)slots[at + validate_slots(*k)];
            bad = validate_bad_array(p, size, 1, *k == 'B');
            break;
        }
        default: return MAPI_E_INVALID_PARAMETER;
        }
        if (bad) return MAPI_E_INVALID_PARAMETER;
        previous = (ULONG)raw;
    }
    return S_OK;
}

HRESULT WINAPI __ValidateParameters(int method, LPVOID this_slot)
{
    const uintptr_t *slots = this_slot;
    if (!slots || IsBadReadPtr(slots, sizeof(*slots)) || validate_bad_unknown((const void *)slots[0])) return MAPI_E_INVALID_PARAMETER;
    return validate_arguments(method, slots + 1);
}

HRESULT WINAPI __CPPValidateParameters(int method, const LPVOID first)
{
    return validate_arguments(method, first);
}

HRESULT WINAPI HrValidateParameters(int method, LPVOID *first)
{
    return validate_arguments(method, (const uintptr_t *)first);
}
