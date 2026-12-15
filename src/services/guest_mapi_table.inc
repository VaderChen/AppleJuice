/* CreateTable／ITableData 與其 IMAPITable view（由 guest_mapi_packed.c 包含，需在 guest_mapi_prop_data.inc 之後）。
   設計決策與限制：
   - 列以索引欄（ulPropTagIndexColumn，完整標籤相同）識別；列的值以 CreateTable 的 ALLOCATEBUFFER 配置根緩衝區、
     ALLOCATEMORE 掛上資料，取代或刪除時以 FREEBUFFER 釋放。表格型別只供 GetStatus 回報，所有 view 都隨資料即時更新。
   - 未排序的 view 依表格資料順序；排序以 LPropCompareProp 比較，缺少排序欄的列排在最前，相同鍵維持原順序；
     不支援分類（cCategories>0）與多值實例排序（MVI_FLAG），傳回 MAPI_E_TOO_COMPLEX。
   - 限制條件：RES_SUBRESTRICTION 對表格列一律不成立；字串型別不互相轉換；非多值標籤套用在多值欄位時任一值成立即成立；
     巢狀深度上限 TABLE_RESTRICTION_DEPTH，超過傳回 MAPI_E_TOO_COMPLEX。
   - TBL_ASYNC／TBL_BATCH 都同步完成：Abort 傳回 MAPI_E_UNABLE_TO_ABORT，WaitForCompletion 立即完成。
   - 通知在釋放表格鎖後由呼叫 ITableData 的執行緒同步呼叫 OnNotify（需要轉到其他執行緒者自行以 HrThisThreadAdviseSink 包裝）。
     propIndex／propPrior 為索引欄的值；HrModifyRows／HrDeleteRows 在單一 view 產生超過 8 筆事件，或通知配置失敗時，
     該 view 改收一筆 TABLE_CHANGED；HrDeleteRows(TAD_ALL_ROWS) 送 TABLE_RELOAD；HrNotify 送給所有已 Advise 的 view。
   - 書籤上限 TABLE_BOOKMARK_LIMIT；書籤指向的列離開 view 時改指同一位置的列並傳回 MAPI_W_POSITION_CHANGED。
     SortTable 清除全部書籤並把游標移到開頭；Restrict 保留書籤、游標移到開頭。
   - QueryRows 的負數列數依文件：游標先後退再正向讀取，未設 TBL_NOADVANCE 時游標停在最後一筆之後。
   - HrQueryRow／HrEnumRow 傳回的 SRow 與其值放在同一個根緩衝區（一次 FREEBUFFER 釋放）；QueryRows 的每列 lpProps
     為獨立根緩衝區（FreeProws 慣例）。
   - 可用欄集合＝建立時的欄集合加上曾加入的列中出現過的屬性（依 PROP_ID 累積、略過 PT_ERROR，刪列不減少）：
     新 view 的預設欄與 QueryColumns(TBL_ALL_COLUMNS) 都使用它。欄集合中的 PR_NULL 保留位置一律輸出 PR_NULL。
   - x64 ABI：HrGetView 的 ulCallerData、CALLERRELEASE 的第一個參數與 IMAPITable::Advise／Unadvise 的連線編號依官方
     簽章為 ULONG_PTR（mingw 標頭宣告為 ULONG），虛擬表以官方寬度實作；連線編號只配發 32 位元範圍內的值。
   - 欄位值：欄標籤為 PT_UNSPECIFIED 時沿用列中的型別；PT_STRING8／PT_UNICODE 互轉；其他型別不符視為不存在
     （PT_ERROR／MAPI_E_NOT_FOUND）。 */
STDAPI_(ULONG) FBadRow(LPSRow lprow); /* mapival.h 不可包含（見 guest_mapi_validate.inc），依其原型宣告 */
STDAPI_(ULONG) FBadProp(LPSPropValue lpprop);
STDAPI_(ULONG) FBadColumnSet(LPSPropTagArray lpptaCols);

enum { TABLE_RESTRICTION_DEPTH = 64, TABLE_BOOKMARK_LIMIT = 256, TABLE_BATCH_EVENTS = 8 };
#define TABLE_APPEND ((ULONG)~0u) /* table_put：附加；也用作「沒有事件上限」 */
#ifndef RES_ANNOTATION
#define RES_ANNOTATION ((ULONG)0x0000000C)
#endif

typedef struct TableRow {
    ULONG references; /* 表格、各 view、書籤各一份；只在表格鎖內變動 */
    BOOL alive;
    ULONG count;
    LPSPropValue props; /* 根緩衝區 */
    LPSPropValue index; /* 指向 props 內的索引欄 */
} TableRow;

typedef struct TableBookmark {
    struct TableBookmark *next;
    BOOKMARK id;
    TableRow *row; /* NULL 表示表格結尾 */
    ULONG position;
} TableBookmark;

/* 官方簽章（x64 為 ULONG_PTR）；mingw 的 CALLERRELEASE 宣告為 ULONG */
typedef void (WINAPI TableCallerRelease)(ULONG_PTR caller_data, LPTABLEDATA data, LPMAPITABLE view);
/* 依官方寬度實作的方法放入 mingw 虛擬表的槽（先轉成通用函式指標，避免 -Wcast-function-type） */
#define TABLE_SLOT(vtable, slot, function) ((__typeof__(((vtable *)0)->slot))(void (*)(void))(function))

typedef struct TableSink {
    struct TableSink *next;
    ULONG connection;
    IMAPIAdviseSink *sink;
} TableSink;

typedef struct TableData TableData;
typedef struct TableView {
    IMAPITable iface;
    LONG references;
    TableData *table; /* 持有 table->iface 的一份參考；以下欄位都受 table->lock 保護 */
    struct TableView *prev, *next;
    TableCallerRelease *on_release;
    ULONG_PTR caller_data;
    LPSPropTagArray columns;
    LPSSortOrderSet sort;       /* NULL：不排序 */
    LPSRestriction restriction; /* NULL：全部列 */
    TableRow **rows;
    ULONG count, capacity, cursor;
    TableBookmark *bookmarks;
    ULONG bookmark_count;
    BOOKMARK next_bookmark;
    TableSink *sinks;
    ULONG next_connection;
    ULONG batch_events;
    BOOL batch_overflow;
    HRESULT last_error;
    const char *last_method;
} TableView;

struct TableData {
    ITableData iface;
    LONG references;
    CRITICAL_SECTION lock;
    LPALLOCATEBUFFER allocate;
    LPALLOCATEMORE more;
    LPFREEBUFFER release;
    ULONG type, index_tag;
    SPropTagArray *seen; /* 可用欄集合（行程堆積），受 lock 保護 */
    ULONG seen_capacity;
    TableRow **rows;
    ULONG count, capacity;
    TableView *views;
};

typedef struct TableNotice {
    struct TableNotice *next;
    TableView *view;
    NOTIFICATION *note;
    IMAPIAdviseSink **sinks;
    ULONG sink_count;
} TableNotice;

typedef struct TableNotices {
    TableNotice *head;
    TableNotice **tail;
} TableNotices;

static TableData *table_data(ITableData *iface) { return (TableData *)iface; }
static TableView *table_view(IMAPITable *iface) { return (TableView *)iface; }

/* ---- 列與值 ---- */

static void table_row_release(TableData *d, TableRow *row)
{
    if (--row->references) return;
    d->release(row->props);
    HeapFree(GetProcessHeap(), 0, row);
}

static const SPropValue *table_index_of(const TableData *d, const SPropValue *props, ULONG count)
{
    for (ULONG i = 0; i < count; ++i)
        if (props[i].ulPropTag == d->index_tag) return &props[i];
    return NULL;
}

static BOOL table_same_index(const SPropValue *a, const SPropValue *b)
{
    return a->ulPropTag == b->ulPropTag && LPropCompareProp((LPSPropValue)a, (LPSPropValue)b) == 0;
}

/* 呼叫時須持鎖 */
static ULONG table_find(const TableData *d, const SPropValue *index)
{
    for (ULONG i = 0; i < d->count; ++i)
        if (table_same_index(d->rows[i]->index, index)) return i;
    return d->count;
}

/* 在鎖外把呼叫端的列複製成獨立的 TableRow（references 為 0） */
static HRESULT table_stage(TableData *d, const SPropValue *props, ULONG count, TableRow **out)
{
    *out = NULL;
    ULONG bytes;
    if (!product(count ? count : 1, sizeof(SPropValue), &bytes)) return MAPI_E_NOT_ENOUGH_MEMORY;
    TableRow *row = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*row));
    if (!row) return MAPI_E_NOT_ENOUGH_MEMORY;
    LPSPropValue values = NULL;
    HRESULT hr = d->allocate(bytes, (void **)&values);
    if (SUCCEEDED(hr) && !values) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    for (ULONG i = 0; SUCCEEDED(hr) && i < count; ++i) hr = PropCopyMore(&values[i], (LPSPropValue)&props[i], d->more, values);
    if (FAILED(hr)) {
        if (values) d->release(values);
        HeapFree(GetProcessHeap(), 0, row);
        return hr;
    }
    row->alive = TRUE;
    row->count = count;
    row->props = values;
    row->index = (LPSPropValue)table_index_of(d, values, count);
    *out = row;
    return S_OK;
}

static void table_unstage(TableData *d, TableRow *row)
{
    if (!row) return;
    d->release(row->props);
    HeapFree(GetProcessHeap(), 0, row);
}

static const SPropValue *table_prop_by_id(const SPropValue *props, ULONG count, ULONG tag)
{
    for (ULONG i = 0; i < count; ++i)
        if (PROP_ID(props[i].ulPropTag) == PROP_ID(tag)) return &props[i];
    return NULL;
}

/* 依欄標籤輸出一筆值（資料掛在 root 下） */
static SCODE table_column_value(TableData *d, const SPropValue *props, ULONG count, ULONG tag, void *root, SPropValue *dst)
{
    if (tag == PR_NULL) { /* SetColumns 文件：保留位置在每一列都傳回 PR_NULL */
        dst->ulPropTag = PR_NULL;
        dst->dwAlignPad = 0;
        dst->Value.li.QuadPart = 0;
        return S_OK;
    }
    const SPropValue *p = table_prop_by_id(props, count, tag);
    const ULONG want = PROP_TYPE(tag), have = p ? PROP_TYPE(p->ulPropTag) : PT_UNSPECIFIED;
    if (p && have != PT_ERROR && (want == PT_UNSPECIFIED || want == have)) return PropCopyMore(dst, (LPSPropValue)p, d->more, root);
    if (p && prop_string_type(want) && prop_string_type(have) && (want & MV_FLAG) == (have & MV_FLAG))
        return prop_convert_string(p, want, d->more, root, dst);
    if (p && have == PT_ERROR) {
        prop_error_value(dst, PROP_ID(tag), p->Value.err);
        return S_OK;
    }
    prop_error_value(dst, PROP_ID(tag), MAPI_E_NOT_FOUND);
    return S_OK;
}

/* 依欄集合投影一列。root 為 NULL 時值陣列自成根緩衝區 */
static SCODE table_project(TableData *d, const SPropValue *props, ULONG count, const SPropTagArray *columns, void *root,
                           LPSPropValue *out)
{
    *out = NULL;
    const ULONG n = columns->cValues;
    ULONG bytes;
    if (!product(n ? n : 1, sizeof(SPropValue), &bytes)) return MAPI_E_NOT_ENOUGH_MEMORY;
    LPSPropValue values = NULL;
    SCODE sc = root ? d->more(bytes, root, (void **)&values) : d->allocate(bytes, (void **)&values);
    if (SUCCEEDED(sc) && !values) sc = MAPI_E_NOT_ENOUGH_MEMORY;
    if (FAILED(sc)) return sc;
    void *base = root ? root : values;
    for (ULONG i = 0; SUCCEEDED(sc) && i < n; ++i) sc = table_column_value(d, props, count, columns->aulPropTag[i], base, &values[i]);
    if (FAILED(sc)) {
        if (!root) d->release(values);
        return sc;
    }
    *out = values;
    return S_OK;
}

/* SRow 與值在同一個根緩衝區 */
static HRESULT table_row_out(TableData *d, const TableRow *row, LPSRow *out)
{
    LPSRow result = NULL;
    HRESULT hr = d->allocate(sizeof(SRow), (void **)&result);
    if (SUCCEEDED(hr) && !result) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    if (FAILED(hr)) return hr;
    result->ulAdrEntryPad = 0;
    result->cValues = row->count;
    result->lpProps = NULL;
    ULONG bytes;
    hr = product(row->count ? row->count : 1, sizeof(SPropValue), &bytes) ? d->more(bytes, result, (void **)&result->lpProps)
                                                                         : MAPI_E_NOT_ENOUGH_MEMORY;
    if (SUCCEEDED(hr) && !result->lpProps) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    for (ULONG i = 0; SUCCEEDED(hr) && i < row->count; ++i)
        hr = PropCopyMore(&result->lpProps[i], &row->props[i], d->more, result);
    if (FAILED(hr)) {
        d->release(result);
        return hr;
    }
    *out = result;
    return S_OK;
}

static HRESULT table_copy_tags(TableData *d, const SPropTagArray *src, LPSPropTagArray *out)
{
    *out = NULL;
    ULONG bytes;
    if (!product(src->cValues, sizeof(ULONG), &bytes) || bytes > 0xffffff00u) return MAPI_E_NOT_ENOUGH_MEMORY;
    bytes += (ULONG)offsetof(SPropTagArray, aulPropTag);
    LPSPropTagArray tags = NULL;
    HRESULT hr = d->allocate(bytes, (void **)&tags);
    if (SUCCEEDED(hr) && !tags) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    if (FAILED(hr)) return hr;
    tags->cValues = src->cValues;
    for (ULONG i = 0; i < src->cValues; ++i) tags->aulPropTag[i] = src->aulPropTag[i];
    *out = tags;
    return S_OK;
}

/* ---- 限制條件 ---- */

static BOOL table_restriction_ok(const SRestriction *r, ULONG depth)
{
    if (depth > TABLE_RESTRICTION_DEPTH) return FALSE;
    switch (r->rt) {
    case RES_AND:
    case RES_OR:
        for (ULONG i = 0; i < r->res.resAnd.cRes; ++i)
            if (!table_restriction_ok(&r->res.resAnd.lpRes[i], depth + 1)) return FALSE;
        return TRUE;
    case RES_NOT: return table_restriction_ok(r->res.resNot.lpRes, depth + 1);
    case RES_SUBRESTRICTION: return table_restriction_ok(r->res.resSub.lpRes, depth + 1);
    case RES_COMMENT:
    case RES_ANNOTATION: return !r->res.resComment.lpRes || table_restriction_ok(r->res.resComment.lpRes, depth + 1);
    default: return TRUE;
    }
}

static BOOL table_mv_element(const SPropValue *mv, ULONG i, SPropValue *out)
{
    out->ulPropTag = PROP_TAG(PROP_TYPE(mv->ulPropTag) & ~MVI_FLAG, PROP_ID(mv->ulPropTag));
    out->dwAlignPad = 0;
    switch (PROP_TYPE(mv->ulPropTag) & ~MV_INSTANCE) {
    case PT_MV_I2: out->Value.i = mv->Value.MVi.lpi[i]; return TRUE;
    case PT_MV_LONG: out->Value.l = mv->Value.MVl.lpl[i]; return TRUE;
    case PT_MV_R4: out->Value.flt = mv->Value.MVflt.lpflt[i]; return TRUE;
    case PT_MV_DOUBLE: out->Value.dbl = mv->Value.MVdbl.lpdbl[i]; return TRUE;
    case PT_MV_CURRENCY: out->Value.cur = mv->Value.MVcur.lpcur[i]; return TRUE;
    case PT_MV_APPTIME: out->Value.at = mv->Value.MVat.lpat[i]; return TRUE;
    case PT_MV_SYSTIME: out->Value.ft = mv->Value.MVft.lpft[i]; return TRUE;
    case PT_MV_STRING8: out->Value.lpszA = mv->Value.MVszA.lppszA[i]; return TRUE;
    case PT_MV_UNICODE: out->Value.lpszW = mv->Value.MVszW.lppszW[i]; return TRUE;
    case PT_MV_BINARY: out->Value.bin = mv->Value.MVbin.lpbin[i]; return TRUE;
    case PT_MV_CLSID: out->Value.lpguid = &mv->Value.MVguid.lpguid[i]; return TRUE;
    case PT_MV_I8: out->Value.li = mv->Value.MVli.lpli[i]; return TRUE;
    default: return FALSE;
    }
}

typedef struct TableTest {
    BOOL content;
    ULONG relop, fuzzy;
    const SPropValue *value;
} TableTest;

static BOOL table_test_value(const SPropValue *p, const TableTest *t)
{
    if (t->content) return FPropContainsProp((LPSPropValue)p, (LPSPropValue)t->value, t->fuzzy);
    if (t->relop > RELOP_RE) return FALSE; /* FBadRestriction 已拒絕；RELOP_RE（字串規則運算式）由 FPropCompareProp 處理 */
    return FPropCompareProp((LPSPropValue)p, t->relop, (LPSPropValue)t->value);
}

/* 依標籤找出列中的值並測試；非多值標籤套用在多值欄位時任一值成立即成立 */
static BOOL table_test(const TableRow *row, ULONG tag, const TableTest *t)
{
    const ULONG type = PROP_TYPE(tag), base = type & ~MVI_FLAG;
    const BOOL instance = (type & MV_INSTANCE) != 0; /* MVI 標籤：逐一比對多值欄位的每個值 */
    for (ULONG i = 0; i < row->count; ++i) {
        const SPropValue *p = &row->props[i];
        if (PROP_ID(p->ulPropTag) != PROP_ID(tag)) continue;
        const ULONG have = PROP_TYPE(p->ulPropTag);
        if (!instance && have == type) return table_test_value(p, t);
        if ((instance || !(type & MV_FLAG)) && have == (base | MV_FLAG)) {
            for (ULONG k = 0; k < p->Value.MVl.cValues; ++k) {
                SPropValue element;
                if (table_mv_element(p, k, &element) && table_test_value(&element, t)) return TRUE;
            }
            return FALSE;
        }
    }
    return FALSE;
}

static const SPropValue *table_exact(const TableRow *row, ULONG tag)
{
    for (ULONG i = 0; i < row->count; ++i)
        if (row->props[i].ulPropTag == tag) return &row->props[i];
    return NULL;
}

static BOOL table_relop(ULONG relop, ULONG a, ULONG b)
{
    switch (relop) {
    case RELOP_LT: return a < b;
    case RELOP_LE: return a <= b;
    case RELOP_GT: return a > b;
    case RELOP_GE: return a >= b;
    case RELOP_EQ: return a == b;
    case RELOP_NE: return a != b;
    default: return FALSE;
    }
}

/* 深度已由 table_restriction_ok 限制 */
static BOOL table_match(const TableRow *row, const SRestriction *r)
{
    switch (r->rt) {
    case RES_AND:
        for (ULONG i = 0; i < r->res.resAnd.cRes; ++i)
            if (!table_match(row, &r->res.resAnd.lpRes[i])) return FALSE;
        return TRUE;
    case RES_OR:
        for (ULONG i = 0; i < r->res.resOr.cRes; ++i)
            if (table_match(row, &r->res.resOr.lpRes[i])) return TRUE;
        return FALSE;
    case RES_NOT: return !table_match(row, r->res.resNot.lpRes);
    case RES_CONTENT: {
        TableTest t = {TRUE, 0, r->res.resContent.ulFuzzyLevel, r->res.resContent.lpProp};
        return table_test(row, r->res.resContent.ulPropTag, &t);
    }
    case RES_PROPERTY: {
        TableTest t = {FALSE, r->res.resProperty.relop, 0, r->res.resProperty.lpProp};
        return table_test(row, r->res.resProperty.ulPropTag, &t);
    }
    case RES_COMPAREPROPS: {
        const SPropValue *a = table_exact(row, r->res.resCompareProps.ulPropTag1);
        const SPropValue *b = table_exact(row, r->res.resCompareProps.ulPropTag2);
        return a && b && r->res.resCompareProps.relop <= RELOP_RE &&
               FPropCompareProp((LPSPropValue)a, r->res.resCompareProps.relop, (LPSPropValue)b);
    }
    case RES_BITMASK: {
        const SPropValue *p = table_exact(row, PROP_TAG(PT_LONG, PROP_ID(r->res.resBitMask.ulPropTag)));
        if (!p) return FALSE;
        const BOOL zero = ((ULONG)p->Value.l & r->res.resBitMask.ulMask) == 0;
        return r->res.resBitMask.relBMR == BMR_EQZ ? zero : r->res.resBitMask.relBMR == BMR_NEZ ? !zero : FALSE;
    }
    case RES_SIZE: {
        const ULONG tag = r->res.resSize.ulPropTag;
        const SPropValue *p = PROP_TYPE(tag) == PT_UNSPECIFIED ? table_prop_by_id(row->props, row->count, tag) : table_exact(row, tag);
        return p && table_relop(r->res.resSize.relop, UlPropSize((LPSPropValue)p), r->res.resSize.cb);
    }
    case RES_EXIST: return table_prop_by_id(row->props, row->count, r->res.resExist.ulPropTag) != NULL;
    case RES_COMMENT:
    case RES_ANNOTATION: return !r->res.resComment.lpRes || table_match(row, r->res.resComment.lpRes);
    default: return FALSE; /* RES_SUBRESTRICTION：表格列沒有子物件 */
    }
}

static SCODE table_copy_value(TableData *d, const SPropValue *src, void *root, LPSPropValue *out)
{
    *out = NULL;
    if (!src) return S_OK;
    LPSPropValue value = NULL;
    SCODE sc = d->more(sizeof(SPropValue), root, (void **)&value);
    if (SUCCEEDED(sc) && !value) sc = MAPI_E_NOT_ENOUGH_MEMORY;
    if (SUCCEEDED(sc)) sc = PropCopyMore(value, (LPSPropValue)src, d->more, root);
    if (SUCCEEDED(sc)) *out = value;
    return sc;
}

static SCODE table_copy_restrictions(TableData *d, const SRestriction *src, ULONG count, void *root, LPSRestriction *out);

static SCODE table_copy_restriction(TableData *d, const SRestriction *src, void *root, SRestriction *dst)
{
    *dst = *src;
    switch (src->rt) {
    case RES_AND:
    case RES_OR: return table_copy_restrictions(d, src->res.resAnd.lpRes, src->res.resAnd.cRes, root, &dst->res.resAnd.lpRes);
    case RES_NOT: return table_copy_restrictions(d, src->res.resNot.lpRes, 1, root, &dst->res.resNot.lpRes);
    case RES_SUBRESTRICTION: return table_copy_restrictions(d, src->res.resSub.lpRes, 1, root, &dst->res.resSub.lpRes);
    case RES_CONTENT: return table_copy_value(d, src->res.resContent.lpProp, root, &dst->res.resContent.lpProp);
    case RES_PROPERTY: return table_copy_value(d, src->res.resProperty.lpProp, root, &dst->res.resProperty.lpProp);
    case RES_COMMENT:
    case RES_ANNOTATION: {
        SCODE sc = src->res.resComment.lpRes ? table_copy_restrictions(d, src->res.resComment.lpRes, 1, root, &dst->res.resComment.lpRes)
                                             : S_OK;
        dst->res.resComment.lpProp = NULL;
        const ULONG n = src->res.resComment.cValues;
        ULONG bytes;
        if (SUCCEEDED(sc) && n) {
            sc = product(n, sizeof(SPropValue), &bytes) ? d->more(bytes, root, (void **)&dst->res.resComment.lpProp) : MAPI_E_NOT_ENOUGH_MEMORY;
            if (SUCCEEDED(sc) && !dst->res.resComment.lpProp) sc = MAPI_E_NOT_ENOUGH_MEMORY;
            for (ULONG i = 0; SUCCEEDED(sc) && i < n; ++i)
                sc = PropCopyMore(&dst->res.resComment.lpProp[i], &src->res.resComment.lpProp[i], d->more, root);
        }
        return sc;
    }
    default: return S_OK;
    }
}

static SCODE table_copy_restrictions(TableData *d, const SRestriction *src, ULONG count, void *root, LPSRestriction *out)
{
    *out = NULL;
    if (!count) return S_OK;
    ULONG bytes;
    if (!product(count, sizeof(SRestriction), &bytes)) return MAPI_E_NOT_ENOUGH_MEMORY;
    LPSRestriction list = NULL;
    SCODE sc = d->more(bytes, root, (void **)&list);
    if (SUCCEEDED(sc) && !list) sc = MAPI_E_NOT_ENOUGH_MEMORY;
    for (ULONG i = 0; SUCCEEDED(sc) && i < count; ++i) sc = table_copy_restriction(d, &src[i], root, &list[i]);
    if (SUCCEEDED(sc)) *out = list;
    return sc;
}

/* 驗證並深複製呼叫端的限制條件；src 為 NULL 時輸出 NULL */
static HRESULT table_take_restriction(TableData *d, const SRestriction *src, LPSRestriction *out)
{
    *out = NULL;
    if (!src) return S_OK;
    if (FBadRestriction((LPSRestriction)src)) return MAPI_E_INVALID_PARAMETER;
    if (!table_restriction_ok(src, 0)) return MAPI_E_TOO_COMPLEX;
    LPSRestriction copy = NULL;
    HRESULT hr = d->allocate(sizeof(SRestriction), (void **)&copy);
    if (SUCCEEDED(hr) && !copy) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    if (SUCCEEDED(hr)) hr = table_copy_restriction(d, src, copy, copy);
    if (FAILED(hr)) {
        if (copy) d->release(copy);
        return hr;
    }
    *out = copy;
    return S_OK;
}

/* ---- 排序 ---- */

static HRESULT table_take_sort(TableData *d, const SSortOrderSet *src, LPSSortOrderSet *out)
{
    *out = NULL;
    if (!src) return S_OK;
    if (FBadSortOrderSet((LPSSortOrderSet)src)) return MAPI_E_INVALID_PARAMETER;
    if (src->cCategories || src->cExpanded) return MAPI_E_TOO_COMPLEX;
    for (ULONG i = 0; i < src->cSorts; ++i) {
        const SSortOrder *k = &src->aSort[i];
        if (PROP_TYPE(k->ulPropTag) & MV_FLAG) return MAPI_E_TOO_COMPLEX;
        if (k->ulOrder != TABLE_SORT_ASCEND && k->ulOrder != TABLE_SORT_DESCEND && k->ulOrder != TABLE_SORT_COMBINE)
            return MAPI_E_INVALID_PARAMETER;
    }
    if (!src->cSorts) return S_OK;
    ULONG bytes;
    if (!product(src->cSorts, sizeof(SSortOrder), &bytes) || bytes > 0xffffff00u) return MAPI_E_NOT_ENOUGH_MEMORY;
    bytes += (ULONG)offsetof(SSortOrderSet, aSort);
    LPSSortOrderSet sort = NULL;
    HRESULT hr = d->allocate(bytes, (void **)&sort);
    if (SUCCEEDED(hr) && !sort) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    if (FAILED(hr)) return hr;
    copy_bytes((BYTE *)sort, (const BYTE *)src, bytes);
    *out = sort;
    return S_OK;
}

static const SPropValue *table_sort_value(const TableRow *row, ULONG tag)
{
    return PROP_TYPE(tag) == PT_UNSPECIFIED ? table_prop_by_id(row->props, row->count, tag) : table_exact(row, tag);
}

static int table_compare(const SSortOrderSet *sort, const TableRow *a, const TableRow *b)
{
    for (ULONG i = 0; i < sort->cSorts; ++i) {
        const SPropValue *x = table_sort_value(a, sort->aSort[i].ulPropTag), *y = table_sort_value(b, sort->aSort[i].ulPropTag);
        int c;
        if (!x || !y) c = (x != NULL) - (y != NULL);
        else {
            const LONG r = LPropCompareProp((LPSPropValue)x, (LPSPropValue)y);
            c = r < 0 ? -1 : r > 0;
        }
        if (sort->aSort[i].ulOrder == TABLE_SORT_DESCEND) c = -c;
        if (c) return c;
    }
    return 0;
}

/* 穩定排序；配置失敗時改用插入排序 */
static void table_sort_rows(const SSortOrderSet *sort, TableRow **rows, ULONG n)
{
    if (!sort || n < 2) return;
    TableRow **scratch = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)n * sizeof(*scratch));
    if (!scratch) {
        for (ULONG i = 1; i < n; ++i) {
            TableRow *row = rows[i];
            ULONG k = i;
            for (; k && table_compare(sort, rows[k - 1], row) > 0; --k) rows[k] = rows[k - 1];
            rows[k] = row;
        }
        return;
    }
    for (SIZE_T width = 1; width < n; width *= 2) {
        for (SIZE_T low = 0; low + width < n; low += 2 * width) {
            const SIZE_T middle = low + width, high = middle + width < n ? middle + width : n;
            SIZE_T i = low, j = middle, k = low;
            while (i < middle && j < high) scratch[k++] = table_compare(sort, rows[j], rows[i]) < 0 ? rows[j++] : rows[i++];
            while (i < middle) scratch[k++] = rows[i++];
            while (j < high) scratch[k++] = rows[j++];
            for (k = low; k < high; ++k) rows[k] = scratch[k];
        }
    }
    HeapFree(GetProcessHeap(), 0, scratch);
}

/* ---- view 的列清單（呼叫時須持鎖） ---- */

static ULONG table_view_find(const TableView *v, const TableRow *row)
{
    for (ULONG i = 0; i < v->count; ++i)
        if (v->rows[i] == row) return i;
    return v->count;
}

static BOOL table_view_matches(const TableView *v, const TableRow *row)
{
    return row->alive && (!v->restriction || table_match(row, v->restriction));
}

/* 新列在 view 中的位置：排序的 view 放在相同鍵之後；未排序的 view 依表格順序 */
static ULONG table_view_position(const TableData *d, const TableView *v, const TableRow *row)
{
    if (v->sort) {
        ULONG low = 0, high = v->count;
        while (low < high) {
            const ULONG middle = low + (high - low) / 2;
            if (table_compare(v->sort, v->rows[middle], row) <= 0) low = middle + 1;
            else high = middle;
        }
        return low;
    }
    ULONG j = 0;
    for (ULONG i = 0; i < d->count && j < v->count; ++i) {
        if (d->rows[i] == row) return j;
        if (v->rows[j] == d->rows[i]) ++j;
    }
    return j;
}

/* 容量須事先備妥 */
static void table_view_insert(TableView *v, ULONG position, TableRow *row)
{
    for (ULONG i = v->count; i > position; --i) v->rows[i] = v->rows[i - 1];
    v->rows[position] = row;
    ++row->references;
    ++v->count;
    if (position < v->cursor) ++v->cursor;
    for (TableBookmark *b = v->bookmarks; b; b = b->next)
        if (position <= b->position) ++b->position;
}

static void table_view_remove(TableData *d, TableView *v, ULONG position)
{
    TableRow *row = v->rows[position];
    for (ULONG i = position + 1; i < v->count; ++i) v->rows[i - 1] = v->rows[i];
    --v->count;
    if (position < v->cursor) --v->cursor;
    for (TableBookmark *b = v->bookmarks; b; b = b->next)
        if (position < b->position) --b->position;
    table_row_release(d, row);
}

/* 呼叫時須持鎖。可用欄集合預留 extra 個位置，讓之後的 table_note_columns 不需配置 */
static BOOL table_reserve_columns(TableData *d, ULONG extra)
{
    const ULONG limit = 0x3ffffff0u;
    if (d->seen->cValues > limit || extra > limit - d->seen->cValues) return FALSE;
    const ULONG needed = d->seen->cValues + extra;
    if (needed <= d->seen_capacity) return TRUE;
    ULONG capacity = d->seen_capacity > limit / 2 ? limit : d->seen_capacity * 2;
    if (capacity < needed) capacity = needed;
    SPropTagArray *grown = HeapReAlloc(GetProcessHeap(), 0, d->seen, CbNewSPropTagArray(capacity));
    if (!grown) return FALSE;
    d->seen = grown;
    d->seen_capacity = capacity;
    return TRUE;
}

/* 呼叫時須持鎖且已預留：列中新出現的屬性（依 PROP_ID，略過 PT_ERROR）加入可用欄集合 */
static void table_note_columns(TableData *d, const SPropValue *props, ULONG count)
{
    for (ULONG i = 0; i < count; ++i) {
        const ULONG tag = props[i].ulPropTag;
        if (PROP_TYPE(tag) == PT_ERROR) continue;
        ULONG k = 0;
        while (k < d->seen->cValues && PROP_ID(d->seen->aulPropTag[k]) != PROP_ID(tag)) ++k;
        if (k == d->seen->cValues && k < d->seen_capacity) d->seen->aulPropTag[d->seen->cValues++] = tag;
    }
}

static BOOL table_reserve_views(TableData *d, ULONG extra)
{
    if (!prop_grow((void **)&d->rows, &d->capacity, d->count + extra, sizeof(*d->rows))) return FALSE;
    for (TableView *v = d->views; v; v = v->next)
        if (!prop_grow((void **)&v->rows, &v->capacity, d->count + extra, sizeof(*v->rows))) return FALSE;
    return TRUE;
}

/* 依目前的限制與排序由表格重建 view 的列 */
static HRESULT table_view_rebuild(TableData *d, TableView *v)
{
    const ULONG capacity = d->count > v->capacity ? d->count : v->capacity ? v->capacity : 1;
    TableRow **rows = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)capacity * sizeof(*rows));
    if (!rows) return MAPI_E_NOT_ENOUGH_MEMORY;
    ULONG n = 0;
    for (ULONG i = 0; i < d->count; ++i)
        if (table_view_matches(v, d->rows[i])) rows[n++] = d->rows[i];
    table_sort_rows(v->sort, rows, n);
    for (ULONG i = 0; i < n; ++i) ++rows[i]->references;
    for (ULONG i = 0; i < v->count; ++i) table_row_release(d, v->rows[i]);
    HeapFree(GetProcessHeap(), 0, v->rows);
    v->rows = rows;
    v->count = n;
    v->capacity = capacity;
    return S_OK;
}

/* ---- 通知 ---- */

static void table_batch_begin(TableData *d)
{
    for (TableView *v = d->views; v; v = v->next) {
        v->batch_events = 0;
        v->batch_overflow = FALSE;
    }
}

static void table_notice_push(TableView *v, NOTIFICATION *note, TableNotices *list, TableData *d)
{
    TableNotice *n = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*n));
    if (!n) {
        d->release(note);
        v->batch_overflow = TRUE;
        return;
    }
    n->view = v;
    n->note = note;
    *list->tail = n;
    list->tail = &n->next;
}

static NOTIFICATION *table_notice_new(TableData *d, ULONG event)
{
    NOTIFICATION *note = NULL;
    if (FAILED(d->allocate(sizeof(NOTIFICATION), (void **)&note)) || !note) return NULL;
    ZeroMemory(note, sizeof(*note));
    note->ulEventType = fnevTableModified;
    note->info.tab.ulTableEvent = event;
    note->info.tab.hResult = S_OK;
    note->info.tab.propIndex.ulPropTag = PR_NULL;
    note->info.tab.propPrior.ulPropTag = PR_NULL;
    return note;
}

/* 列事件。position 為列在 view 中（變更後）的位置；props 為通知的列內容（NULL 表示不帶列） */
static void table_notice_row(TableData *d, TableView *v, ULONG event, const SPropValue *index, ULONG position,
                             const SPropValue *props, ULONG count, TableNotices *list)
{
    if (!v->sinks) return;
    ++v->batch_events;
    NOTIFICATION *note = table_notice_new(d, event);
    if (!note) {
        v->batch_overflow = TRUE;
        return;
    }
    TABLE_NOTIFICATION *tab = &note->info.tab;
    SCODE sc = PropCopyMore(&tab->propIndex, (LPSPropValue)index, d->more, note);
    if (SUCCEEDED(sc) && event != TABLE_ROW_DELETED && position && position <= v->count)
        sc = PropCopyMore(&tab->propPrior, v->rows[position - 1]->index, d->more, note);
    if (SUCCEEDED(sc) && props) {
        sc = table_project(d, props, count, v->columns, note, &tab->row.lpProps);
        if (SUCCEEDED(sc)) tab->row.cValues = v->columns->cValues;
    }
    if (FAILED(sc)) {
        d->release(note);
        v->batch_overflow = TRUE;
        return;
    }
    table_notice_push(v, note, list, d);
}

static void table_notice_drop(TableData *d, TableNotices *list, TableView *v)
{
    TableNotice **link = &list->head;
    while (*link) {
        TableNotice *n = *link;
        if (n->view != v) {
            link = &n->next;
            continue;
        }
        *link = n->next;
        d->release(n->note);
        HeapFree(GetProcessHeap(), 0, n);
    }
    list->tail = link;
    while (*list->tail) list->tail = &(*list->tail)->next;
}

/* 呼叫時須持鎖：超過上限或有失敗的 view 改送 reset 事件，並為每筆通知取得接收者的參考 */
static void table_notices_finish(TableData *d, TableNotices *list, ULONG limit, ULONG reset)
{
    for (TableView *v = d->views; v; v = v->next) {
        if (!v->sinks || (!v->batch_overflow && v->batch_events <= limit)) continue;
        table_notice_drop(d, list, v);
        NOTIFICATION *note = table_notice_new(d, reset);
        if (note) table_notice_push(v, note, list, d);
    }
    for (TableNotice *n = list->head; n; n = n->next) {
        ULONG count = 0;
        for (TableSink *s = n->view->sinks; s; s = s->next) ++count;
        n->sinks = count ? HeapAlloc(GetProcessHeap(), 0, (SIZE_T)count * sizeof(*n->sinks)) : NULL;
        if (!n->sinks) continue;
        for (TableSink *s = n->view->sinks; s; s = s->next) {
            s->sink->lpVtbl->AddRef(s->sink);
            n->sinks[n->sink_count++] = s->sink;
        }
    }
}

/* 鎖外送出並釋放 */
static void table_notices_deliver(TableData *d, TableNotices *list)
{
    TableNotice *n = list->head;
    list->head = NULL;
    list->tail = &list->head;
    while (n) {
        TableNotice *next = n->next;
        for (ULONG i = 0; i < n->sink_count; ++i) {
            n->sinks[i]->lpVtbl->OnNotify(n->sinks[i], 1, n->note);
            n->sinks[i]->lpVtbl->Release(n->sinks[i]);
        }
        HeapFree(GetProcessHeap(), 0, n->sinks);
        d->release(n->note);
        HeapFree(GetProcessHeap(), 0, n);
        n = next;
    }
}

/* ---- 資料變更（呼叫時須持鎖，容量已備妥） ---- */

/* row 已在表格中（新加入或內容已更新）：依各 view 的限制與排序調整位置並記錄事件 */
static void table_update_views(TableData *d, TableRow *row, BOOL added, TableNotices *list)
{
    for (TableView *v = d->views; v; v = v->next) {
        const ULONG old = added ? v->count : table_view_find(v, row);
        const BOOL had = old < v->count, match = table_view_matches(v, row);
        if (had) table_view_remove(d, v, old);
        if (match) {
            const ULONG position = table_view_position(d, v, row);
            table_view_insert(v, position, row);
            table_notice_row(d, v, had ? TABLE_ROW_MODIFIED : TABLE_ROW_ADDED, row->index, position, row->props, row->count, list);
        } else if (had) {
            table_notice_row(d, v, TABLE_ROW_DELETED, row->index, 0, NULL, 0, list);
        }
    }
}

/* 把暫存列併入表格：索引相同者取代內容，否則插入 position（d->count 表示附加） */
static void table_apply(TableData *d, TableRow *staged, ULONG position, TableNotices *list)
{
    table_note_columns(d, staged->props, staged->count);
    const ULONG existing = table_find(d, staged->index);
    if (existing < d->count) {
        TableRow *row = d->rows[existing];
        LPSPropValue old = row->props;
        row->props = staged->props;
        row->count = staged->count;
        row->index = staged->index;
        HeapFree(GetProcessHeap(), 0, staged);
        d->release(old);
        table_update_views(d, row, FALSE, list);
        return;
    }
    for (ULONG i = d->count; i > position; --i) d->rows[i] = d->rows[i - 1];
    d->rows[position] = staged;
    staged->references = 1;
    ++d->count;
    table_update_views(d, staged, TRUE, list);
}

static void table_remove(TableData *d, ULONG index, BOOL notify, TableNotices *list)
{
    TableRow *row = d->rows[index];
    for (ULONG i = index + 1; i < d->count; ++i) d->rows[i - 1] = d->rows[i];
    --d->count;
    row->alive = FALSE;
    for (TableView *v = d->views; v; v = v->next) {
        const ULONG position = table_view_find(v, row);
        if (position >= v->count) continue;
        if (notify) table_notice_row(d, v, TABLE_ROW_DELETED, row->index, 0, NULL, 0, list);
        table_view_remove(d, v, position);
    }
    table_row_release(d, row);
}

/* ---- IMAPITable view ---- */

static HRESULT table_result(TableView *v, const char *method, HRESULT hr)
{
    if (FAILED(hr)) {
        EnterCriticalSection(&v->table->lock);
        v->last_error = hr;
        v->last_method = method;
        LeaveCriticalSection(&v->table->lock);
    }
    return hr;
}

static HRESULT WINAPI view_query(IMAPITable *iface, REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!iid) return E_INVALIDARG;
    if (!prop_ole_iid(iid, 0) && !prop_ole_iid(iid, 0x00020301)) return E_NOINTERFACE;
    InterlockedIncrement(&table_view(iface)->references);
    *out = iface;
    return S_OK;
}

static ULONG WINAPI view_addref(IMAPITable *iface) { return (ULONG)InterlockedIncrement(&table_view(iface)->references); }

static void view_free_bookmark(TableData *d, TableBookmark *b)
{
    if (b->row) table_row_release(d, b->row);
    HeapFree(GetProcessHeap(), 0, b);
}

static ULONG WINAPI view_release(IMAPITable *iface)
{
    TableView *v = table_view(iface);
    const LONG left = InterlockedDecrement(&v->references);
    if (left) return (ULONG)left;
    TableData *d = v->table;
    EnterCriticalSection(&d->lock);
    if (v->prev) v->prev->next = v->next;
    else d->views = v->next;
    if (v->next) v->next->prev = v->prev;
    for (ULONG i = 0; i < v->count; ++i) table_row_release(d, v->rows[i]);
    while (v->bookmarks) {
        TableBookmark *b = v->bookmarks;
        v->bookmarks = b->next;
        view_free_bookmark(d, b);
    }
    TableSink *sinks = v->sinks;
    v->sinks = NULL;
    LeaveCriticalSection(&d->lock);
    while (sinks) {
        TableSink *s = sinks;
        sinks = s->next;
        s->sink->lpVtbl->Release(s->sink);
        HeapFree(GetProcessHeap(), 0, s);
    }
    if (v->on_release) v->on_release(v->caller_data, &d->iface, iface);
    HeapFree(GetProcessHeap(), 0, v->rows);
    if (v->columns) d->release(v->columns);
    if (v->sort) d->release(v->sort);
    if (v->restriction) d->release(v->restriction);
    HeapFree(GetProcessHeap(), 0, v);
    d->iface.lpVtbl->Release(&d->iface);
    return 0;
}

static HRESULT WINAPI view_last_error(IMAPITable *iface, HRESULT code, ULONG flags, LPMAPIERROR *out)
{
    TableView *v = table_view(iface);
    if (!out) return MAPI_E_INVALID_PARAMETER;
    *out = NULL;
    if (flags & ~MAPI_UNICODE) return MAPI_E_UNKNOWN_FLAGS;
    EnterCriticalSection(&v->table->lock);
    const char *method = FAILED(code) && code == v->last_error ? v->last_method : NULL;
    LeaveCriticalSection(&v->table->lock);
    if (!method) return S_OK;
    return mapi_error_out(v->table->allocate, v->table->more, v->table->release, "IMAPITable", method, code, flags, out);
}

static HRESULT WINAPI view_advise(IMAPITable *iface, ULONG mask, LPMAPIADVISESINK sink, ULONG_PTR *connection)
{
    TableView *v = table_view(iface);
    if (!sink || !connection) return table_result(v, "Advise", MAPI_E_INVALID_PARAMETER);
    *connection = 0;
    if (!(mask & fnevTableModified)) return table_result(v, "Advise", MAPI_E_INVALID_PARAMETER);
    TableSink *s = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*s));
    if (!s) return table_result(v, "Advise", MAPI_E_NOT_ENOUGH_MEMORY);
    sink->lpVtbl->AddRef(sink);
    s->sink = sink;
    EnterCriticalSection(&v->table->lock);
    if (!++v->next_connection) ++v->next_connection;
    s->connection = v->next_connection;
    s->next = v->sinks;
    v->sinks = s;
    LeaveCriticalSection(&v->table->lock);
    *connection = s->connection;
    return S_OK;
}

static HRESULT WINAPI view_unadvise(IMAPITable *iface, ULONG_PTR connection)
{
    TableView *v = table_view(iface);
    TableSink *found = NULL;
    EnterCriticalSection(&v->table->lock);
    for (TableSink **link = &v->sinks; *link; link = &(*link)->next)
        if ((*link)->connection == connection) {
            found = *link;
            *link = found->next;
            break;
        }
    LeaveCriticalSection(&v->table->lock);
    if (!found) return table_result(v, "Unadvise", MAPI_E_NOT_FOUND);
    found->sink->lpVtbl->Release(found->sink);
    HeapFree(GetProcessHeap(), 0, found);
    return S_OK;
}

static HRESULT WINAPI view_status(IMAPITable *iface, ULONG *status, ULONG *type)
{
    TableView *v = table_view(iface);
    if (!status || !type) return table_result(v, "GetStatus", MAPI_E_INVALID_PARAMETER);
    *status = TBLSTAT_COMPLETE;
    *type = v->table->type;
    return S_OK;
}

static HRESULT WINAPI view_set_columns(IMAPITable *iface, LPSPropTagArray tags, ULONG flags)
{
    TableView *v = table_view(iface);
    if (!tags || FBadColumnSet(tags)) return table_result(v, "SetColumns", MAPI_E_INVALID_PARAMETER);
    if (flags & ~(TBL_ASYNC | TBL_BATCH)) return table_result(v, "SetColumns", MAPI_E_UNKNOWN_FLAGS);
    LPSPropTagArray copy = NULL;
    HRESULT hr = table_copy_tags(v->table, tags, &copy);
    if (FAILED(hr)) return table_result(v, "SetColumns", hr);
    EnterCriticalSection(&v->table->lock);
    LPSPropTagArray old = v->columns;
    v->columns = copy;
    LeaveCriticalSection(&v->table->lock);
    v->table->release(old);
    return S_OK;
}

static HRESULT WINAPI view_query_columns(IMAPITable *iface, ULONG flags, LPSPropTagArray *out)
{
    TableView *v = table_view(iface);
    TableData *d = v->table;
    if (!out) return table_result(v, "QueryColumns", MAPI_E_INVALID_PARAMETER);
    *out = NULL;
    if (flags & ~TBL_ALL_COLUMNS) return table_result(v, "QueryColumns", MAPI_E_UNKNOWN_FLAGS);
    EnterCriticalSection(&d->lock);
    HRESULT hr = S_OK;
    LPSPropTagArray tags = NULL;
    hr = table_copy_tags(d, flags & TBL_ALL_COLUMNS ? d->seen : v->columns, &tags);
    LeaveCriticalSection(&d->lock);
    if (FAILED(hr)) return table_result(v, "QueryColumns", hr);
    *out = tags;
    return S_OK;
}

static HRESULT WINAPI view_row_count(IMAPITable *iface, ULONG flags, ULONG *count)
{
    TableView *v = table_view(iface);
    if (!count) return table_result(v, "GetRowCount", MAPI_E_INVALID_PARAMETER);
    *count = 0;
    if (flags) return table_result(v, "GetRowCount", MAPI_E_UNKNOWN_FLAGS);
    EnterCriticalSection(&v->table->lock);
    *count = v->count;
    LeaveCriticalSection(&v->table->lock);
    return S_OK;
}

/* 呼叫時須持鎖。書籤所指的列已離開 view 時改指同一位置並傳回 MAPI_W_POSITION_CHANGED */
static HRESULT table_bookmark(TableView *v, BOOKMARK bookmark, ULONG *position)
{
    if (bookmark == BOOKMARK_BEGINNING) *position = 0;
    else if (bookmark == BOOKMARK_CURRENT) *position = v->cursor;
    else if (bookmark == BOOKMARK_END) *position = v->count;
    else {
        TableBookmark *b = v->bookmarks;
        while (b && b->id != bookmark) b = b->next;
        if (!b) return MAPI_E_INVALID_BOOKMARK;
        if (!b->row || (b->position < v->count && v->rows[b->position] == b->row)) {
            *position = b->position < v->count ? b->position : v->count;
            return S_OK;
        }
        const ULONG found = table_view_find(v, b->row);
        if (found < v->count) {
            b->position = found;
            *position = found;
            return S_OK;
        }
        table_row_release(v->table, b->row);
        b->row = NULL;
        if (b->position > v->count) b->position = v->count;
        if (b->position < v->count) {
            b->row = v->rows[b->position];
            ++b->row->references;
        }
        *position = b->position;
        return MAPI_W_POSITION_CHANGED;
    }
    return S_OK;
}

static HRESULT WINAPI view_seek(IMAPITable *iface, BOOKMARK origin, LONG count, LONG *sought)
{
    TableView *v = table_view(iface);
    if (sought) *sought = 0;
    EnterCriticalSection(&v->table->lock);
    ULONG start = 0;
    HRESULT hr = table_bookmark(v, origin, &start);
    if (SUCCEEDED(hr)) {
        LONGLONG target = (LONGLONG)start + count;
        if (target < 0) target = 0;
        if (target > (LONGLONG)v->count) target = v->count;
        v->cursor = (ULONG)target;
        if (sought) *sought = (LONG)(target - (LONGLONG)start);
    }
    LeaveCriticalSection(&v->table->lock);
    return table_result(v, "SeekRow", hr);
}

static HRESULT WINAPI view_seek_approx(IMAPITable *iface, ULONG numerator, ULONG denominator)
{
    TableView *v = table_view(iface);
    if (!denominator) return table_result(v, "SeekRowApprox", MAPI_E_INVALID_PARAMETER);
    EnterCriticalSection(&v->table->lock);
    v->cursor = numerator >= denominator ? v->count : (ULONG)((ULONGLONG)numerator * v->count / denominator);
    LeaveCriticalSection(&v->table->lock);
    return S_OK;
}

static HRESULT WINAPI view_position(IMAPITable *iface, ULONG *row, ULONG *numerator, ULONG *denominator)
{
    TableView *v = table_view(iface);
    if (!row || !numerator || !denominator) return table_result(v, "QueryPosition", MAPI_E_INVALID_PARAMETER);
    EnterCriticalSection(&v->table->lock);
    *row = v->cursor;
    *numerator = v->count ? v->cursor : 0;
    *denominator = v->count ? v->count : 1;
    LeaveCriticalSection(&v->table->lock);
    return S_OK;
}

static HRESULT WINAPI view_find(IMAPITable *iface, LPSRestriction restriction, BOOKMARK origin, ULONG flags)
{
    TableView *v = table_view(iface);
    if (!restriction || FBadRestriction(restriction)) return table_result(v, "FindRow", MAPI_E_INVALID_PARAMETER);
    if (flags & ~DIR_BACKWARD) return table_result(v, "FindRow", MAPI_E_UNKNOWN_FLAGS);
    if (!table_restriction_ok(restriction, 0)) return table_result(v, "FindRow", MAPI_E_TOO_COMPLEX);
    EnterCriticalSection(&v->table->lock);
    ULONG start = 0;
    HRESULT hr = table_bookmark(v, origin, &start);
    if (SUCCEEDED(hr)) {
        HRESULT found = MAPI_E_NOT_FOUND;
        if (flags & DIR_BACKWARD) {
            for (ULONG i = start; i-- > 0;)
                if (table_match(v->rows[i], restriction)) {
                    v->cursor = i;
                    found = hr;
                    break;
                }
        } else {
            for (ULONG i = start; i < v->count; ++i)
                if (table_match(v->rows[i], restriction)) {
                    v->cursor = i;
                    found = hr;
                    break;
                }
        }
        hr = found;
    }
    LeaveCriticalSection(&v->table->lock);
    return table_result(v, "FindRow", hr);
}

static HRESULT WINAPI view_restrict(IMAPITable *iface, LPSRestriction restriction, ULONG flags)
{
    TableView *v = table_view(iface);
    TableData *d = v->table;
    if (flags & ~(TBL_ASYNC | TBL_BATCH)) return table_result(v, "Restrict", MAPI_E_UNKNOWN_FLAGS);
    LPSRestriction copy = NULL;
    HRESULT hr = table_take_restriction(d, restriction, &copy);
    if (FAILED(hr)) return table_result(v, "Restrict", hr);
    EnterCriticalSection(&d->lock);
    LPSRestriction old = v->restriction;
    v->restriction = copy;
    hr = table_view_rebuild(d, v);
    if (FAILED(hr)) v->restriction = old;
    else v->cursor = 0;
    LeaveCriticalSection(&d->lock);
    if (FAILED(hr)) {
        if (copy) d->release(copy);
        return table_result(v, "Restrict", hr);
    }
    if (old) d->release(old);
    return S_OK;
}

static HRESULT WINAPI view_create_bookmark(IMAPITable *iface, BOOKMARK *out)
{
    TableView *v = table_view(iface);
    if (!out) return table_result(v, "CreateBookmark", MAPI_E_INVALID_PARAMETER);
    *out = 0;
    TableBookmark *b = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*b));
    if (!b) return table_result(v, "CreateBookmark", MAPI_E_NOT_ENOUGH_MEMORY);
    EnterCriticalSection(&v->table->lock);
    HRESULT hr = S_OK;
    if (v->bookmark_count >= TABLE_BOOKMARK_LIMIT) {
        hr = MAPI_E_UNABLE_TO_COMPLETE;
    } else {
        for (BOOL unique = FALSE; !unique;) { /* 避開預先定義的書籤與仍在使用的編號 */
            if (++v->next_bookmark <= BOOKMARK_END) v->next_bookmark = BOOKMARK_END + 1;
            unique = TRUE;
            for (TableBookmark *e = v->bookmarks; e && unique; e = e->next) unique = e->id != v->next_bookmark;
        }
        b->id = v->next_bookmark;
        b->position = v->cursor;
        if (v->cursor < v->count) {
            b->row = v->rows[v->cursor];
            ++b->row->references;
        }
        b->next = v->bookmarks;
        v->bookmarks = b;
        ++v->bookmark_count;
        *out = b->id;
    }
    LeaveCriticalSection(&v->table->lock);
    if (FAILED(hr)) {
        HeapFree(GetProcessHeap(), 0, b);
        return table_result(v, "CreateBookmark", hr);
    }
    return S_OK;
}

static HRESULT WINAPI view_free_bookmark_method(IMAPITable *iface, BOOKMARK bookmark)
{
    TableView *v = table_view(iface);
    if (bookmark <= BOOKMARK_END) return S_OK;
    HRESULT hr = MAPI_E_INVALID_BOOKMARK;
    EnterCriticalSection(&v->table->lock);
    for (TableBookmark **link = &v->bookmarks; *link; link = &(*link)->next)
        if ((*link)->id == bookmark) {
            TableBookmark *b = *link;
            *link = b->next;
            --v->bookmark_count;
            view_free_bookmark(v->table, b);
            hr = S_OK;
            break;
        }
    LeaveCriticalSection(&v->table->lock);
    return table_result(v, "FreeBookmark", hr);
}

static HRESULT WINAPI view_sort(IMAPITable *iface, LPSSortOrderSet sort, ULONG flags)
{
    TableView *v = table_view(iface);
    TableData *d = v->table;
    if (!sort) return table_result(v, "SortTable", MAPI_E_INVALID_PARAMETER);
    if (flags & ~(TBL_ASYNC | TBL_BATCH)) return table_result(v, "SortTable", MAPI_E_UNKNOWN_FLAGS);
    LPSSortOrderSet copy = NULL;
    HRESULT hr = table_take_sort(d, sort, &copy);
    if (FAILED(hr)) return table_result(v, "SortTable", hr);
    EnterCriticalSection(&d->lock);
    LPSSortOrderSet old = v->sort;
    v->sort = copy;
    if (copy) table_sort_rows(copy, v->rows, v->count);
    else hr = table_view_rebuild(d, v); /* 取消排序：回到表格順序 */
    if (FAILED(hr)) {
        v->sort = old;
    } else {
        v->cursor = 0;
        while (v->bookmarks) {
            TableBookmark *b = v->bookmarks;
            v->bookmarks = b->next;
            view_free_bookmark(d, b);
        }
        v->bookmark_count = 0;
    }
    LeaveCriticalSection(&d->lock);
    if (FAILED(hr)) return table_result(v, "SortTable", hr);
    if (old) d->release(old);
    return S_OK;
}

static HRESULT WINAPI view_query_sort(IMAPITable *iface, LPSSortOrderSet *out)
{
    TableView *v = table_view(iface);
    TableData *d = v->table;
    if (!out) return table_result(v, "QuerySortOrder", MAPI_E_INVALID_PARAMETER);
    *out = NULL;
    EnterCriticalSection(&d->lock);
    const ULONG bytes = v->sort ? (ULONG)CbSSortOrderSet(v->sort) : (ULONG)CbNewSSortOrderSet(0);
    LPSSortOrderSet sort = NULL;
    HRESULT hr = d->allocate(bytes, (void **)&sort);
    if (SUCCEEDED(hr) && !sort) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    if (SUCCEEDED(hr)) {
        if (v->sort) copy_bytes((BYTE *)sort, (const BYTE *)v->sort, bytes);
        else ZeroMemory(sort, bytes);
    }
    LeaveCriticalSection(&d->lock);
    if (FAILED(hr)) return table_result(v, "QuerySortOrder", hr);
    *out = sort;
    return S_OK;
}

static HRESULT WINAPI view_query_rows(IMAPITable *iface, LONG count, ULONG flags, LPSRowSet *out)
{
    TableView *v = table_view(iface);
    TableData *d = v->table;
    if (!out || !count) return table_result(v, "QueryRows", MAPI_E_INVALID_PARAMETER);
    *out = NULL;
    if (flags & ~TBL_NOADVANCE) return table_result(v, "QueryRows", MAPI_E_UNKNOWN_FLAGS);
    EnterCriticalSection(&d->lock);
    ULONG first = v->cursor, last = v->cursor;
    if (count > 0) {
        last = (ULONGLONG)v->cursor + (ULONG)count < v->count ? v->cursor + (ULONG)count : v->count;
    } else {
        const ULONGLONG back = (ULONGLONG)(-(LONGLONG)count);
        first = back < v->cursor ? v->cursor - (ULONG)back : 0;
    }
    const ULONG n = last - first;
    LPSRowSet rows = NULL;
    HRESULT hr = d->allocate((ULONG)CbNewSRowSet(n), (void **)&rows);
    if (SUCCEEDED(hr) && !rows) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    ULONG done = 0;
    for (; SUCCEEDED(hr) && done < n; ++done) {
        const TableRow *row = v->rows[first + done];
        SRow *dst = &rows->aRow[done];
        dst->ulAdrEntryPad = 0;
        dst->cValues = 0;
        dst->lpProps = NULL;
        hr = table_project(d, row->props, row->count, v->columns, NULL, &dst->lpProps);
        if (SUCCEEDED(hr)) dst->cValues = v->columns->cValues;
    }
    if (FAILED(hr)) {
        if (rows) {
            for (ULONG i = 0; i < done; ++i)
                if (rows->aRow[i].lpProps) d->release(rows->aRow[i].lpProps);
            d->release(rows);
        }
    } else {
        rows->cRows = n;
        v->cursor = flags & TBL_NOADVANCE ? first : last;
    }
    LeaveCriticalSection(&d->lock);
    if (FAILED(hr)) return table_result(v, "QueryRows", hr);
    *out = rows;
    return S_OK;
}

static HRESULT WINAPI view_abort(IMAPITable *iface)
{
    return table_result(table_view(iface), "Abort", MAPI_E_UNABLE_TO_ABORT);
}

static HRESULT WINAPI view_expand(IMAPITable *iface, ULONG key_size, LPBYTE key, ULONG count, ULONG flags, LPSRowSet *rows, ULONG *more)
{
    (void)key_size;
    (void)key;
    (void)count;
    (void)flags;
    if (rows) *rows = NULL;
    if (more) *more = 0;
    return table_result(table_view(iface), "ExpandRow", MAPI_E_NO_SUPPORT);
}

static HRESULT WINAPI view_collapse(IMAPITable *iface, ULONG key_size, LPBYTE key, ULONG flags, ULONG *count)
{
    (void)key_size;
    (void)key;
    (void)flags;
    if (count) *count = 0;
    return table_result(table_view(iface), "CollapseRow", MAPI_E_NO_SUPPORT);
}

static HRESULT WINAPI view_wait(IMAPITable *iface, ULONG flags, ULONG timeout, ULONG *status)
{
    (void)iface;
    (void)flags;
    (void)timeout;
    if (status) *status = TBLSTAT_COMPLETE;
    return S_OK;
}

static HRESULT WINAPI view_get_collapse(IMAPITable *iface, ULONG flags, ULONG key_size, LPBYTE key, ULONG *size, LPBYTE *state)
{
    (void)flags;
    (void)key_size;
    (void)key;
    if (size) *size = 0;
    if (state) *state = NULL;
    return table_result(table_view(iface), "GetCollapseState", MAPI_E_NO_SUPPORT);
}

static HRESULT WINAPI view_set_collapse(IMAPITable *iface, ULONG flags, ULONG size, LPBYTE state, BOOKMARK *location)
{
    (void)flags;
    (void)size;
    (void)state;
    if (location) *location = BOOKMARK_BEGINNING;
    return table_result(table_view(iface), "SetCollapseState", MAPI_E_NO_SUPPORT);
}

static IMAPITableVtbl table_view_vtable = {
    view_query, view_addref, view_release, view_last_error, TABLE_SLOT(IMAPITableVtbl, Advise, view_advise),
    TABLE_SLOT(IMAPITableVtbl, Unadvise, view_unadvise), view_status, view_set_columns,
    view_query_columns, view_row_count, view_seek, view_seek_approx, view_position, view_find, view_restrict,
    view_create_bookmark, view_free_bookmark_method, view_sort, view_query_sort, view_query_rows, view_abort, view_expand,
    view_collapse, view_wait, view_get_collapse, view_set_collapse,
};

/* ---- ITableData ---- */

static HRESULT WINAPI tdata_query(ITableData *iface, REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!iid) return E_INVALIDARG;
    if (!prop_ole_iid(iid, 0) && !prop_ole_iid(iid, 0x00020316)) return E_NOINTERFACE;
    InterlockedIncrement(&table_data(iface)->references);
    *out = iface;
    return S_OK;
}

static ULONG WINAPI tdata_addref(ITableData *iface) { return (ULONG)InterlockedIncrement(&table_data(iface)->references); }

static ULONG WINAPI tdata_release(ITableData *iface)
{
    TableData *d = table_data(iface);
    const LONG left = InterlockedDecrement(&d->references);
    if (left) return (ULONG)left;
    /* view 各持有一份參考，這裡已沒有 view */
    for (ULONG i = 0; i < d->count; ++i) table_row_release(d, d->rows[i]);
    HeapFree(GetProcessHeap(), 0, d->rows);
    HeapFree(GetProcessHeap(), 0, d->seen);
    DeleteCriticalSection(&d->lock);
    HeapFree(GetProcessHeap(), 0, d);
    return 0;
}

static HRESULT WINAPI tdata_get_view(ITableData *iface, LPSSortOrderSet sort, TableCallerRelease *on_release,
                                     ULONG_PTR caller_data, LPMAPITABLE *out)
{
    TableData *d = table_data(iface);
    if (!out) return MAPI_E_INVALID_PARAMETER;
    *out = NULL;
    if (on_release && IsBadCodePtr((FARPROC)(void *)on_release)) return MAPI_E_INVALID_PARAMETER;
    TableView *v = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*v));
    if (!v) return MAPI_E_NOT_ENOUGH_MEMORY;
    v->iface.lpVtbl = &table_view_vtable;
    v->references = 1;
    v->table = d;
    v->on_release = on_release;
    v->caller_data = caller_data;
    v->next_bookmark = BOOKMARK_END;
    HRESULT hr = table_take_sort(d, sort, &v->sort);
    if (SUCCEEDED(hr)) {
        EnterCriticalSection(&d->lock);
        hr = table_copy_tags(d, d->seen, &v->columns); /* 預設欄：可用欄集合（含之前列帶入的新欄） */
        if (SUCCEEDED(hr)) hr = table_view_rebuild(d, v);
        if (SUCCEEDED(hr)) {
            v->next = d->views;
            if (d->views) d->views->prev = v;
            d->views = v;
        }
        LeaveCriticalSection(&d->lock);
    }
    if (FAILED(hr)) {
        if (v->sort) d->release(v->sort);
        if (v->columns) d->release(v->columns);
        HeapFree(GetProcessHeap(), 0, v);
        return hr;
    }
    iface->lpVtbl->AddRef(iface);
    *out = &v->iface;
    return S_OK;
}

static HRESULT table_finish(TableData *d, TableNotices *list, ULONG limit, ULONG reset)
{
    table_notices_finish(d, list, limit, reset);
    LeaveCriticalSection(&d->lock);
    table_notices_deliver(d, list);
    return S_OK;
}

/* 加入或取代一列；position 為 TABLE_APPEND 時附加，否則插入該位置（索引已存在時失敗） */
static HRESULT table_put(TableData *d, const SRow *src, ULONG position)
{
    if (!src || FBadRow((LPSRow)src)) return MAPI_E_INVALID_PARAMETER;
    if (!table_index_of(d, src->lpProps, src->cValues)) return MAPI_E_INVALID_PARAMETER;
    TableRow *staged = NULL;
    HRESULT hr = table_stage(d, src->lpProps, src->cValues, &staged);
    if (FAILED(hr)) return hr;
    TableNotices list = {NULL, &list.head};
    EnterCriticalSection(&d->lock);
    if (position != TABLE_APPEND && (position > d->count || table_find(d, staged->index) < d->count)) hr = MAPI_E_INVALID_PARAMETER;
    else if (!table_reserve_views(d, 1) || !table_reserve_columns(d, staged->count)) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    if (FAILED(hr)) {
        LeaveCriticalSection(&d->lock);
        table_unstage(d, staged);
        return hr;
    }
    table_batch_begin(d);
    table_apply(d, staged, position == TABLE_APPEND ? d->count : position, &list);
    return table_finish(d, &list, TABLE_APPEND, TABLE_CHANGED);
}

static HRESULT WINAPI tdata_modify_row(ITableData *iface, LPSRow row) { return table_put(table_data(iface), row, TABLE_APPEND); }

static HRESULT WINAPI tdata_insert_row(ITableData *iface, ULONG position, LPSRow row)
{
    return position == TABLE_APPEND ? MAPI_E_INVALID_PARAMETER : table_put(table_data(iface), row, position);
}

static BOOL table_bad_index(const TableData *d, const SPropValue *index)
{
    return !index || IsBadReadPtr(index, sizeof(*index)) || index->ulPropTag != d->index_tag || FBadProp((LPSPropValue)index);
}

static HRESULT WINAPI tdata_delete_row(ITableData *iface, LPSPropValue index)
{
    TableData *d = table_data(iface);
    if (table_bad_index(d, index)) return MAPI_E_INVALID_PARAMETER;
    TableNotices list = {NULL, &list.head};
    EnterCriticalSection(&d->lock);
    const ULONG found = table_find(d, index);
    if (found >= d->count) {
        LeaveCriticalSection(&d->lock);
        return MAPI_E_NOT_FOUND;
    }
    table_batch_begin(d);
    table_remove(d, found, TRUE, &list);
    return table_finish(d, &list, TABLE_APPEND, TABLE_CHANGED);
}

static HRESULT WINAPI tdata_query_row(ITableData *iface, LPSPropValue index, LPSRow *out, ULONG *position)
{
    TableData *d = table_data(iface);
    if (!out || table_bad_index(d, index)) return MAPI_E_INVALID_PARAMETER;
    *out = NULL;
    EnterCriticalSection(&d->lock);
    const ULONG found = table_find(d, index);
    HRESULT hr = found < d->count ? table_row_out(d, d->rows[found], out) : MAPI_E_NOT_FOUND;
    LeaveCriticalSection(&d->lock);
    if (SUCCEEDED(hr) && position) *position = found;
    return hr;
}

static HRESULT WINAPI tdata_enum_row(ITableData *iface, ULONG number, LPSRow *out)
{
    TableData *d = table_data(iface);
    if (!out) return MAPI_E_INVALID_PARAMETER;
    *out = NULL;
    EnterCriticalSection(&d->lock);
    HRESULT hr = number < d->count ? table_row_out(d, d->rows[number], out) : S_OK;
    LeaveCriticalSection(&d->lock);
    return hr;
}

static HRESULT WINAPI tdata_notify(ITableData *iface, ULONG flags, ULONG count, LPSPropValue props)
{
    TableData *d = table_data(iface);
    if (flags) return MAPI_E_UNKNOWN_FLAGS;
    SRow row = {0, count, props};
    if (!count || !props || FBadRow(&row)) return MAPI_E_INVALID_PARAMETER;
    const SPropValue *index = table_index_of(d, props, count);
    if (!index) return MAPI_E_INVALID_PARAMETER;
    TableNotices list = {NULL, &list.head};
    EnterCriticalSection(&d->lock);
    table_batch_begin(d);
    const ULONG found = table_find(d, index);
    for (TableView *v = d->views; v; v = v->next) {
        const ULONG position = found < d->count ? table_view_find(v, d->rows[found]) : v->count;
        table_notice_row(d, v, TABLE_ROW_MODIFIED, index, position < v->count ? position : 0, props, count, &list);
    }
    return table_finish(d, &list, TABLE_APPEND, TABLE_CHANGED);
}

static HRESULT WINAPI tdata_modify_rows(ITableData *iface, ULONG flags, LPSRowSet rows)
{
    TableData *d = table_data(iface);
    if (flags) return MAPI_E_UNKNOWN_FLAGS;
    if (!rows || FBadRowSet(rows)) return MAPI_E_INVALID_PARAMETER;
    for (ULONG i = 0; i < rows->cRows; ++i)
        if (!table_index_of(d, rows->aRow[i].lpProps, rows->aRow[i].cValues)) return MAPI_E_INVALID_PARAMETER;
    if (!rows->cRows) return S_OK;
    TableRow **staged = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (SIZE_T)rows->cRows * sizeof(*staged));
    if (!staged) return MAPI_E_NOT_ENOUGH_MEMORY;
    HRESULT hr = S_OK;
    for (ULONG i = 0; SUCCEEDED(hr) && i < rows->cRows; ++i) hr = table_stage(d, rows->aRow[i].lpProps, rows->aRow[i].cValues, &staged[i]);
    TableNotices list = {NULL, &list.head};
    ULONG columns = 0;
    for (ULONG i = 0; SUCCEEDED(hr) && i < rows->cRows; ++i)
        columns = staged[i]->count > 0x3ffffff0u - columns ? 0x3ffffff0u : columns + staged[i]->count;
    if (SUCCEEDED(hr)) {
        EnterCriticalSection(&d->lock);
        if (d->count > TABLE_APPEND - rows->cRows || !table_reserve_views(d, rows->cRows) || !table_reserve_columns(d, columns)) {
            hr = MAPI_E_NOT_ENOUGH_MEMORY;
            LeaveCriticalSection(&d->lock);
        }
    }
    if (FAILED(hr)) {
        for (ULONG i = 0; i < rows->cRows; ++i) table_unstage(d, staged[i]);
        HeapFree(GetProcessHeap(), 0, staged);
        return hr;
    }
    table_batch_begin(d);
    for (ULONG i = 0; i < rows->cRows; ++i) table_apply(d, staged[i], d->count, &list);
    HeapFree(GetProcessHeap(), 0, staged);
    return table_finish(d, &list, TABLE_BATCH_EVENTS, TABLE_CHANGED);
}

static HRESULT WINAPI tdata_delete_rows(ITableData *iface, ULONG flags, LPSRowSet rows, ULONG *deleted)
{
    TableData *d = table_data(iface);
    if (deleted) *deleted = 0;
    if (flags & ~TAD_ALL_ROWS) return MAPI_E_UNKNOWN_FLAGS;
    if (!(flags & TAD_ALL_ROWS) && (!rows || FBadRowSet(rows))) return MAPI_E_INVALID_PARAMETER;
    TableNotices list = {NULL, &list.head};
    ULONG count = 0;
    EnterCriticalSection(&d->lock);
    table_batch_begin(d);
    if (flags & TAD_ALL_ROWS) {
        count = d->count;
        while (d->count) table_remove(d, d->count - 1, FALSE, &list);
        for (TableView *v = d->views; v; v = v->next) v->batch_overflow = TRUE; /* 由 finish 改送 TABLE_RELOAD */
        if (deleted) *deleted = count;
        return table_finish(d, &list, 0, TABLE_RELOAD);
    }
    for (ULONG i = 0; i < rows->cRows; ++i) {
        const SPropValue *index = table_index_of(d, rows->aRow[i].lpProps, rows->aRow[i].cValues);
        const ULONG found = index ? table_find(d, index) : d->count;
        if (found >= d->count) continue;
        table_remove(d, found, TRUE, &list);
        ++count;
    }
    if (deleted) *deleted = count;
    return table_finish(d, &list, TABLE_BATCH_EVENTS, TABLE_CHANGED);
}

static ITableDataVtbl table_data_vtable = {
    tdata_query, tdata_addref, tdata_release, TABLE_SLOT(ITableDataVtbl, HrGetView, tdata_get_view), tdata_modify_row, tdata_delete_row, tdata_query_row,
    tdata_enum_row, tdata_notify, tdata_insert_row, tdata_modify_rows, tdata_delete_rows,
};

SCODE WINAPI CreateTable(LPCIID iface_id, ALLOCATEBUFFER *allocate, ALLOCATEMORE *more, FREEBUFFER *release, LPVOID reserved,
                         ULONG type, ULONG index_tag, LPSPropTagArray columns, LPTABLEDATA *out)
{
    if (!out) return MAPI_E_INVALID_PARAMETER;
    *out = NULL;
    if (iface_id && (IsBadReadPtr(iface_id, sizeof(IID)) || (!prop_ole_iid(iface_id, 0) && !prop_ole_iid(iface_id, 0x00020316))))
        return MAPI_E_INTERFACE_NOT_SUPPORTED;
    if (!allocate || !more || !release || reserved || type > TBLTYPE_DYNAMIC) return MAPI_E_INVALID_PARAMETER;
    const ULONG index_type = PROP_TYPE(index_tag);
    if ((index_type & MV_FLAG) || index_type == PT_UNSPECIFIED || index_type == PT_NULL || index_type == PT_ERROR ||
        index_type == PT_OBJECT)
        return MAPI_E_INVALID_PARAMETER;
    if (!columns || FBadColumnSet(columns)) return MAPI_E_INVALID_PARAMETER;
    TableData *d = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*d));
    if (!d) return MAPI_E_NOT_ENOUGH_MEMORY;
    d->iface.lpVtbl = &table_data_vtable;
    d->references = 1;
    d->allocate = allocate;
    d->more = more;
    d->release = release;
    d->type = type;
    d->index_tag = index_tag;
    d->seen_capacity = columns->cValues ? columns->cValues : 1;
    d->seen = HeapAlloc(GetProcessHeap(), 0, CbNewSPropTagArray(d->seen_capacity));
    if (!d->seen) {
        HeapFree(GetProcessHeap(), 0, d);
        return MAPI_E_NOT_ENOUGH_MEMORY;
    }
    d->seen->cValues = columns->cValues;
    for (ULONG i = 0; i < columns->cValues; ++i) d->seen->aulPropTag[i] = columns->aulPropTag[i];
    InitializeCriticalSection(&d->lock);
    *out = &d->iface;
    return S_OK;
}
