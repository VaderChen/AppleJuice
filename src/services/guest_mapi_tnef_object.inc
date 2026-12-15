/* mapi32 OpenTnefStream／OpenTnefStreamEx 與 ITnef：MAPI 訊息與 TNEF 串流（MS-OXTNEF）互轉。
   由 guest_mapi_packed.c 包含（需在 guest_mapi_tnef.inc、guest_mapi_rtf_stream.inc 之後）。
   設計決策與限制：
   - 串流：簽章 0x223E9F78、16 位元 key，之後每個屬性為 Level（1）＋ID（4）＋長度（4）＋資料＋校驗和（資料位元組總和 mod 65536）。
     訊息層依序為 attTnefVersion、attOemCodepage、舊式屬性、attRecipTable、attMAPIProps；每個附件以 attAttachRendData 開始、
     attAttachment 結束。屬性清單（attMAPIProps、attAttachment、attRecipTable 的每一列）依 MS-OXTNEF 2.1.3.4 編碼：
     純量補齊到 4 位元組；字串／二進位／物件帶值數量與大小（字串含結尾 NUL）；具名屬性帶 GUID、種類與數值 ID 或 UTF-16 名稱。
   - TNEF_BEST_DATA（預設）與 TNEF_COMPATIBILITY：可對應的屬性同時寫成舊式屬性（attMessageClass、attSubject、attBody、
     attDateSent、attDateRecd、attDateModified、attPriority、attMessageStatus、attAttachTitle、attAttachData、attAttachCreateDate、
     attAttachModifyDate、attAttachTransportFilename），並且全部屬性都放進封裝（封裝值優先，讀取端不會遺失資料）；
     TNEF_PURE 只寫 attMAPIProps、attRecipTable、attAttachRendData、attAttachment。attAttachTitle 取 PR_ATTACH_LONG_FILENAME（沒有時
     PR_ATTACH_FILENAME）；attAttachData 只用於 ATTACH_BY_VALUE。RENDDATA 的附件方法與呈現位置、attAttachData 與資料物件的介面取自
     附件本身的 PR_ATTACH_METHOD／PR_RENDERING_POSITION（SetProps 的覆寫值優先），不受屬性選擇影響。Unicode 值無法無損轉成行程字碼頁（WC_NO_BEST_FIT_CHARS 用到預設字元）
     時不寫對應的舊式屬性。附件資料物件超過巢狀上限時不輸出，記一筆 PR_ATTACH_DATA_OBJ 的 MAPI_E_TOO_COMPLEX 問題。
   - AddProps 的屬性選擇依旗標累積：TNEF_PROP_INCLUDE 取聯集、TNEF_PROP_EXCLUDE 取排除聯集，之後的呼叫可改變模式；
     MESSAGE_ONLY／ATTACHMENTS_ONLY 決定套用到訊息或附件，CONTAINED／CONTAINED_TNEF 只套用到 ulElemID 的附件（0 為訊息）。
     PR_MESSAGE_RECIPIENTS／PR_MESSAGE_ATTACHMENTS 被選取時編碼收件者表與附件。CONTAINED 的 lpvData 不另外輸出檔案。
     附件的資料物件：內嵌訊息編成巢狀 TNEF 串流（IID_IMessage），ATTACH_OLE 的儲存體以複合文件位元組（IID_IStorage）。
   - Finish 輸出的 key 為開啟時的 key；附件標籤的序號為 key＋附件在附件表（依 PR_ATTACH_NUM 排序）中的位置。
   - 解碼（ExtractProps；Finish 在尚未擷取時擷取全部）：從開啟時串流目前位置讀到結尾並快取；舊式屬性對應到 MAPI 屬性
     （DTR 日期視為 UTC），封裝屬性之後寫入所以優先；附件以 CreateAttach 建立、群組結束時 SaveChanges。
     標頭後第一個屬性必須是訊息層 attTnefVersion（長度 4、值 0x00010000），否則整個串流視為損毀（MAPI_E_CORRUPT_DATA）。
     attOemCodepage 與行程字碼頁不同且有效時，舊式字串與封裝中的 PT_STRING8／PT_MV_STRING8 依該字碼頁轉成 PT_UNICODE。
     舊式屬性的對應：attMessageClass／attOriginalMessageClass（比對舊式類別表時忽略「Microsoft Mail v3.0 」前綴，表格外的值保留原文）、attSubject、attBody、
     attDateSent／Recd／Modified／Start／End、attAidOwner、attRequestRes、attPriority、attMessageStatus、attFrom（trpidOneOff 另建
     MS-OXCDATA 的 one-off PR_SENDER_ENTRYID，其他 trpid 記一筆 MAPI_E_NO_SUPPORT 問題）、attAttachTitle（長檔名與 8.3 檔名）。
     attOwner／attSentFor 的值格式未經規格核對，不解碼（封裝中的 PR_SENT_REPRESENTING_*／PR_RCVD_REPRESENTING_* 照常寫入）。
     附件資料物件依開頭的 IID 還原：IMessage（巢狀 TNEF）、IStorage（複合文件）、IStream（寫成 PR_ATTACH_DATA_BIN）；
     其他 IID 記一筆 MAPI_E_NO_SUPPORT 問題。已加入收件者或已建立附件後，即使解碼失敗，之後的擷取也不會重複建立。
     未知屬性略過；校驗和不符的屬性略過並記一筆 MAPI_E_CORRUPT_DATA 問題（訊息類別兩個屬性依 MS-OXTNEF 2.3.3.4 不核對校驗和）；簽章、Level 或長度損毀時傳回 MAPI_E_CORRUPT_DATA；
     單一屬性清單無法解析時停止該清單並記一筆 ulPropTag 0、MAPI_E_UNABLE_TO_COMPLETE 的問題，繼續下一個屬性。
   - OpenTaggedBody：讀取時在附件的 PR_RENDERING_POSITION（字元位置）插入「[[名稱 : 序號 in 串流名稱]]」（ANSI 本文）；
     以 MAPI_MODIFY 開啟時，Commit 會移除標籤、把對應附件的 PR_RENDERING_POSITION 設為標籤位置並寫回 PR_BODY_A。
   - 問題陣列只在傳回 S_OK 時輸出，以 MAPIFreeBuffer 釋放。 */

enum { TNEF_DEPTH_LIMIT = 8, TNEF_TAG_LENGTH = 12 };
#define TNEF_DATA_LIMIT 0x7ffffff0u

static const GUID tnef_iid_itnef = {0x00020319, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
static const GUID tnef_iid_message = {0x00020307, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
static const GUID tnef_iid_storage = {0x0000000b, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
static const GUID tnef_iid_stream = {0x0000000c, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};

typedef struct TnefSelect {
    ULONG mode; /* 0：未選取、TNEF_PROP_INCLUDE、TNEF_PROP_EXCLUDE */
    ULONG *ids;
    ULONG count, capacity;
} TnefSelect;

typedef struct TnefContained {
    ULONG element;
    TnefSelect select;
} TnefContained;

typedef struct TnefOverride {
    ULONG element;       /* 附件的 PR_ATTACH_NUM（message 為 FALSE 時） */
    LPSPropValue values; /* MAPIAllocateBuffer 的單一根 */
    ULONG count;
    BOOL message;        /* 套用到訊息本身；附件編號 0 與訊息不可混用 */
} TnefOverride;

static BOOL tnef_override_applies(const TnefOverride *o, ULONG element, BOOL message)
{
    return message ? o->message : !o->message && o->element == element;
}

typedef struct TnefProblems {
    STnefProblem *items;
    ULONG count, capacity;
} TnefProblems;

typedef struct TnefPlan {
    TnefSelect message, attachments;
    TnefContained *contained;
    ULONG contained_count, contained_capacity;
    TnefOverride *overrides;
    ULONG override_count, override_capacity;
    BOOL recipients;           /* EncodeRecips 已呼叫 */
    BOOL attachments_explicit; /* 曾以 TNEF_PROP_ATTACHMENTS_ONLY 選取附件屬性 */
    LPMAPITABLE recipient_table;
} TnefPlan;

typedef struct Tnef {
    ITnef iface;
    LONG references;
    CRITICAL_SECTION lock;
    IUnknown *support, *book;
    IStream *stream;
    LPMESSAGE message;
    ULONG flags;
    WORD key;
    char name[MAX_PATH + 1];
    TnefPlan plan;
    BOOL header_written, finished, extracted, input_loaded;
    BOOL decoded_recipients, decoded_attachments; /* 已解碼過，之後的 ExtractProps 不再重複建立 */
    RtfBuffer input;
} Tnef;

static Tnef *tnef_of(ITnef *iface) { return (Tnef *)iface; }

/* FBadRgPropVal 在 mapival.h（不可包含，見 guest_mapi_validate.inc），以 FBadProp 逐一核對 */
static BOOL tnef_bad_values(LPSPropValue values, ULONG count)
{
    if (!values || count > UINT32_MAX / sizeof(SPropValue) || IsBadReadPtr(values, (UINT_PTR)count * sizeof(SPropValue))) return TRUE;
    for (ULONG i = 0; i < count; ++i)
        if (FBadProp(&values[i])) return TRUE;
    return FALSE;
}

/* 複製到單一 MAPIAllocateBuffer 根。大小以 ScCopyProps 的寬鬆規則計算：PT_NULL、空二進位與空多值都可以
   （ScCountProps 會拒絕這些值，SetProps／FinishComponent 的覆寫值不受那個限制） */
static HRESULT tnef_copy_values(ULONG count, LPSPropValue props, LPSPropValue *out)
{
    *out = NULL;
    if (!count || count > INT32_MAX) return MAPI_E_INVALID_PARAMETER;
    struct Walk w = {.op = PACKED_BYTES};
    if (!walk_array(&w, (int)count, props, 0)) return MAPI_E_INVALID_PARAMETER;
    LPSPropValue copy = NULL;
    HRESULT hr = MAPIAllocateBuffer(w.used, (void **)&copy);
    if (SUCCEEDED(hr) && !copy) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    if (SUCCEEDED(hr) && FAILED(ScCopyProps((int)count, props, copy, NULL))) hr = MAPI_E_INVALID_PARAMETER;
    if (FAILED(hr)) {
        if (copy) MAPIFreeBuffer(copy);
        return hr;
    }
    *out = copy;
    return S_OK;
}

/* ---------- 共用：選擇集合、問題清單、位元組 ---------- */

static BOOL tnef_listed(const TnefSelect *s, ULONG id)
{
    for (ULONG i = 0; i < s->count; ++i)
        if (s->ids[i] == id) return TRUE;
    return FALSE;
}

static BOOL tnef_selected(const TnefSelect *s, ULONG tag)
{
    if (s->mode == TNEF_PROP_INCLUDE) return tnef_listed(s, PROP_ID(tag));
    if (s->mode == TNEF_PROP_EXCLUDE) return !tnef_listed(s, PROP_ID(tag));
    return FALSE;
}

static HRESULT tnef_select_add(TnefSelect *s, ULONG id)
{
    if (tnef_listed(s, id)) return S_OK;
    if (!prop_grow((void **)&s->ids, &s->capacity, s->count + 1, sizeof(ULONG))) return MAPI_E_NOT_ENOUGH_MEMORY;
    s->ids[s->count++] = id;
    return S_OK;
}

static HRESULT tnef_select_copy(TnefSelect *to, const TnefSelect *from)
{
    *to = (TnefSelect){from->mode, NULL, 0, 0};
    HRESULT hr = S_OK;
    for (ULONG i = 0; SUCCEEDED(hr) && i < from->count; ++i) hr = tnef_select_add(to, from->ids[i]);
    return hr;
}

static void tnef_select_remove(TnefSelect *s, ULONG id)
{
    ULONG kept = 0;
    for (ULONG i = 0; i < s->count; ++i)
        if (s->ids[i] != id) s->ids[kept++] = s->ids[i];
    s->count = kept;
}

/* 合併一次 AddProps：同模式取聯集；模式改變時以新模式為準，並保留先前的選擇意圖 */
static HRESULT tnef_select_merge(TnefSelect *s, ULONG mode, const SPropTagArray *tags)
{
    const ULONG n = tags ? tags->cValues : 0;
    HRESULT hr = S_OK;
    if (s->mode == mode || !s->mode) {
        s->mode = mode;
        for (ULONG i = 0; SUCCEEDED(hr) && i < n; ++i) hr = tnef_select_add(s, PROP_ID(tags->aulPropTag[i]));
    } else if (mode == TNEF_PROP_INCLUDE) { /* 先前為排除：新列出的改為選取 */
        for (ULONG i = 0; i < n; ++i) tnef_select_remove(s, PROP_ID(tags->aulPropTag[i]));
    } else { /* 先前為選取、現在改為排除：排除清單扣除先前選取者 */
        TnefSelect previous = *s;
        *s = (TnefSelect){TNEF_PROP_EXCLUDE, NULL, 0, 0};
        for (ULONG i = 0; SUCCEEDED(hr) && i < n; ++i)
            if (!tnef_listed(&previous, PROP_ID(tags->aulPropTag[i]))) hr = tnef_select_add(s, PROP_ID(tags->aulPropTag[i]));
        HeapFree(GetProcessHeap(), 0, previous.ids);
    }
    return hr;
}

/* 讓 id 不被選取 */
static HRESULT tnef_unselect(TnefSelect *s, ULONG id)
{
    if (s->mode == TNEF_PROP_INCLUDE) tnef_select_remove(s, id);
    else if (s->mode == TNEF_PROP_EXCLUDE) return tnef_select_add(s, id);
    return S_OK;
}

static BOOL tnef_problem(TnefProblems *p, ULONG component, ULONG attribute, ULONG tag, SCODE code)
{
    if (!prop_grow((void **)&p->items, &p->capacity, p->count + 1, sizeof(*p->items))) return FALSE;
    p->items[p->count++] = (STnefProblem){component, attribute, tag, code};
    return TRUE;
}

static HRESULT tnef_problems_out(TnefProblems *p, HRESULT result, LPSTnefProblemArray *out)
{
    HRESULT hr = result;
    if (out) {
        *out = NULL;
        if (p->count && SUCCEEDED(result)) {
            LPSTnefProblemArray array = NULL;
            hr = MAPIAllocateBuffer((ULONG)CbNewSTnefProblemArray(p->count), (void **)&array);
            if (SUCCEEDED(hr) && !array) hr = MAPI_E_NOT_ENOUGH_MEMORY;
            if (SUCCEEDED(hr)) {
                array->cProblem = p->count;
                for (ULONG i = 0; i < p->count; ++i) array->aProblem[i] = p->items[i];
                *out = array;
            }
        }
    }
    HeapFree(GetProcessHeap(), 0, p->items);
    *p = (TnefProblems){NULL, 0, 0};
    return hr;
}

static void tnef_u16(RtfBuffer *b, HRESULT *hr, WORD v)
{
    const BYTE bytes[2] = {(BYTE)v, (BYTE)(v >> 8)};
    if (SUCCEEDED(*hr)) *hr = rtf_append(b, bytes, 2);
}

static void tnef_u32(RtfBuffer *b, HRESULT *hr, ULONG v)
{
    const BYTE bytes[4] = {(BYTE)v, (BYTE)(v >> 8), (BYTE)(v >> 16), (BYTE)(v >> 24)};
    if (SUCCEEDED(*hr)) *hr = rtf_append(b, bytes, 4);
}

static void tnef_bytes(RtfBuffer *b, HRESULT *hr, const void *data, ULONG size)
{
    if (SUCCEEDED(*hr) && size) *hr = rtf_append(b, data, size);
}

static void tnef_pad(RtfBuffer *b, HRESULT *hr, ULONG size)
{
    static const BYTE zero[3] = {0};
    if (size & 3) tnef_bytes(b, hr, zero, 4 - (size & 3));
}

/* 一個 TNEF 屬性：Level、ID、長度、資料、校驗和 */
static void tnef_attribute(RtfBuffer *b, HRESULT *hr, BYTE level, ULONG att, const void *data, ULONG size)
{
    WORD sum = 0;
    for (ULONG i = 0; i < size; ++i) sum = (WORD)(sum + ((const BYTE *)data)[i]);
    if (SUCCEEDED(*hr)) *hr = rtf_append(b, &level, 1);
    tnef_u32(b, hr, att);
    tnef_u32(b, hr, size);
    tnef_bytes(b, hr, data, size);
    tnef_u16(b, hr, sum);
}

static ULONG tnef_get32(const BYTE *p) { return (ULONG)p[0] | (ULONG)p[1] << 8 | (ULONG)p[2] << 16 | (ULONG)p[3] << 24; }
static WORD tnef_get16(const BYTE *p) { return (WORD)(p[0] | p[1] << 8); }

/* FILETIME ⇄ DTR（7 個 WORD：年、月、日、時、分、秒、星期） */
static BOOL tnef_dtr(const FILETIME *time, BYTE dtr[14])
{
    SYSTEMTIME st;
    if (!FileTimeToSystemTime(time, &st)) return FALSE;
    const WORD fields[7] = {st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wDayOfWeek};
    for (int i = 0; i < 7; ++i) {
        dtr[i * 2] = (BYTE)fields[i];
        dtr[i * 2 + 1] = (BYTE)(fields[i] >> 8);
    }
    return TRUE;
}

static BOOL tnef_filetime(const BYTE *dtr, FILETIME *out)
{
    SYSTEMTIME st = {tnef_get16(dtr), tnef_get16(dtr + 2), tnef_get16(dtr + 12), tnef_get16(dtr + 4),
                     tnef_get16(dtr + 6), tnef_get16(dtr + 8), tnef_get16(dtr + 10), 0};
    return SystemTimeToFileTime(&st, out) != 0;
}

static const char *const tnef_classes[][2] = {
    {"IPM.Microsoft Mail.Note", "IPM.Note"},
    {"IPM.Microsoft Mail.Read Receipt", "Report.IPM.Note.IPNRN"},
    {"IPM.Microsoft Mail.Non-Delivery", "Report.IPM.Note.NDR"},
    {"IPM.Microsoft Schedule.MtgReq", "IPM.Schedule.Meeting.Request"},
    {"IPM.Microsoft Schedule.MtgRespP", "IPM.Schedule.Meeting.Resp.Pos"},
    {"IPM.Microsoft Schedule.MtgRespN", "IPM.Schedule.Meeting.Resp.Neg"},
    {"IPM.Microsoft Schedule.MtgRespA", "IPM.Schedule.Meeting.Resp.Tent"},
    {"IPM.Microsoft Schedule.MtgCncl", "IPM.Schedule.Meeting.Canceled"},
};

/* direction 0：MAPI → TNEF 舊式名稱；1：TNEF → MAPI */
static const char *tnef_class_map(const char *name, int direction)
{
    for (unsigned i = 0; i < sizeof(tnef_classes) / sizeof(tnef_classes[0]); ++i)
        if (!lstrcmpiA(name, tnef_classes[i][direction ? 0 : 1])) return tnef_classes[i][direction ? 1 : 0];
    return name;
}

/* ---------- 編碼：取得要寫的屬性 ---------- */

typedef struct TnefValues {
    LPSPropValue values; /* GetProps 的陣列（MAPIAllocateBuffer），大型值改指向 heap 內的緩衝區 */
    ULONG count;
    void **heap;         /* 以 CoTaskMemAlloc 讀入的大型值 */
    ULONG heap_count, heap_capacity;
    LPSPropValue *order; /* 實際輸出的值（含覆寫），行程堆積 */
    ULONG order_count;
    BOOL has_object;     /* 選取了 PR_ATTACH_DATA_OBJ */
} TnefValues;

static void tnef_values_free(TnefValues *v)
{
    if (v->values) MAPIFreeBuffer(v->values);
    for (ULONG i = 0; i < v->heap_count; ++i) CoTaskMemFree(v->heap[i]);
    HeapFree(GetProcessHeap(), 0, v->heap);
    HeapFree(GetProcessHeap(), 0, v->order);
    *v = (TnefValues){0};
}

/* 大型值（GetProps 傳回 MAPI_E_NOT_ENOUGH_MEMORY）以 IStream 讀入；tag 為 GetPropList 的原始標籤 */
static HRESULT tnef_read_large(LPMAPIPROP object, ULONG tag, TnefValues *v, SPropValue *slot)
{
    const ULONG type = PROP_TYPE(tag);
    if (type != PT_BINARY && type != PT_STRING8 && type != PT_UNICODE) return S_FALSE;
    LPUNKNOWN unknown = NULL;
    HRESULT hr = object->lpVtbl->OpenProperty(object, tag, &tnef_iid_stream, STGM_READ, 0, &unknown);
    if (FAILED(hr) || !unknown) return S_FALSE;
    RtfBuffer data = {0};
    hr = rtf_sync_drain((IStream *)unknown, &data);
    unknown->lpVtbl->Release(unknown);
    const ULONG length = data.size;
    static const BYTE terminator[4] = {0};
    /* 字串結尾補 4 個 0：奇數長度的 UTF-16 也有對齊的 L'\0'，不會讀到未初始化的位元組 */
    if (SUCCEEDED(hr)) hr = rtf_append(&data, terminator, sizeof(terminator));
    if (SUCCEEDED(hr) && !prop_grow((void **)&v->heap, &v->heap_capacity, v->heap_count + 1, sizeof(void *))) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    if (FAILED(hr)) {
        CoTaskMemFree(data.bytes);
        return hr;
    }
    v->heap[v->heap_count++] = data.bytes;
    slot->ulPropTag = tag;
    if (type == PT_BINARY) {
        slot->Value.bin.cb = length;
        slot->Value.bin.lpb = data.bytes;
    } else if (type == PT_STRING8) {
        slot->Value.lpszA = (LPSTR)data.bytes;
    } else {
        slot->Value.lpszW = (LPWSTR)(void *)data.bytes;
    }
    return S_OK;
}

/* 依選擇集合取得 object 的屬性，套用計畫中 element 的 SetProps 覆寫 */
static HRESULT tnef_collect(const TnefPlan *plan, LPMAPIPROP object, const TnefSelect *select, ULONG element, BOOL message, TnefValues *v)
{
    *v = (TnefValues){0};
    HRESULT hr = S_OK;
    if (select->mode) {
        LPSPropTagArray list = NULL;
        hr = object->lpVtbl->GetPropList(object, MAPI_UNICODE, &list);
        if (SUCCEEDED(hr) && list) {
            ULONG kept = 0;
            for (ULONG i = 0; i < list->cValues; ++i) {
                const ULONG tag = list->aulPropTag[i];
                if (!tnef_selected(select, tag)) continue;
                if (PROP_TYPE(tag) == PT_OBJECT) { /* 只有附件資料物件另外編碼 */
                    if (PROP_ID(tag) == MSG_DATA_OBJ_ID) v->has_object = TRUE;
                    continue;
                }
                if (PROP_TYPE(tag) == PT_ERROR || PROP_TYPE(tag) == PT_NULL) continue;
                list->aulPropTag[kept++] = tag;
            }
            list->cValues = kept;
            if (kept) {
                hr = object->lpVtbl->GetProps(object, list, MAPI_UNICODE, &v->count, &v->values);
                if (hr == MAPI_W_ERRORS_RETURNED) hr = S_OK;
            }
            /* 大型值（MAPI_E_NOT_ENOUGH_MEMORY）以 GetPropList 的原始型別經 IStream 重讀 */
            for (ULONG i = 0; SUCCEEDED(hr) && v->values && i < v->count && i < list->cValues; ++i)
                if (PROP_TYPE(v->values[i].ulPropTag) == PT_ERROR && v->values[i].Value.err == MAPI_E_NOT_ENOUGH_MEMORY) {
                    const HRESULT got = tnef_read_large(object, list->aulPropTag[i], v, &v->values[i]);
                    if (FAILED(got)) hr = got;
                }
        }
        if (list) MAPIFreeBuffer(list);
    }
    ULONG extra = 0;
    for (ULONG i = 0; i < plan->override_count; ++i)
        if (tnef_override_applies(&plan->overrides[i], element, message)) {
            if (plan->overrides[i].count > UINT32_MAX / 4 - extra) hr = MAPI_E_NOT_ENOUGH_MEMORY;
            else extra += plan->overrides[i].count;
        }
    if (SUCCEEDED(hr) && (v->count > UINT32_MAX / 4 || extra > UINT32_MAX / 4)) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    if (SUCCEEDED(hr)) {
        v->order = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)(v->count + extra + 1) * sizeof(LPSPropValue));
        if (!v->order) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    }
    for (ULONG i = 0; SUCCEEDED(hr) && v->values && i < v->count; ++i)
        if (PROP_TYPE(v->values[i].ulPropTag) != PT_ERROR) v->order[v->order_count++] = &v->values[i];
    for (ULONG i = 0; SUCCEEDED(hr) && i < plan->override_count; ++i) {
        const TnefOverride *o = &plan->overrides[i];
        if (!tnef_override_applies(o, element, message)) continue;
        for (ULONG k = 0; k < o->count; ++k) {
            ULONG at = 0;
            while (at < v->order_count && PROP_ID(v->order[at]->ulPropTag) != PROP_ID(o->values[k].ulPropTag)) ++at;
            v->order[at] = &o->values[k];
            if (at == v->order_count) ++v->order_count;
        }
    }
    if (FAILED(hr)) tnef_values_free(v);
    return hr;
}

/* 從輸出清單移除某個 ID（舊式屬性已無損表示時） */
static void tnef_values_drop(TnefValues *v, ULONG id)
{
    ULONG kept = 0;
    for (ULONG i = 0; i < v->order_count; ++i)
        if (PROP_ID(v->order[i]->ulPropTag) != id) v->order[kept++] = v->order[i];
    v->order_count = kept;
}

static const SPropValue *tnef_find(const TnefValues *v, ULONG tag)
{
    for (ULONG i = 0; i < v->order_count; ++i)
        if (PROP_ID(v->order[i]->ulPropTag) == PROP_ID(tag)) return v->order[i];
    return NULL;
}

/* ---------- 編碼：屬性清單 ---------- */

static ULONG tnef_fixed_width(ULONG type)
{
    switch (type & ~MV_FLAG) {
    case PT_I2: case PT_BOOLEAN: return 2;
    case PT_LONG: case PT_R4: case PT_ERROR: return 4;
    case PT_DOUBLE: case PT_CURRENCY: case PT_APPTIME: case PT_I8: case PT_SYSTIME: return 8;
    case PT_CLSID: return sizeof(GUID);
    default: return 0;
    }
}

static void tnef_put_fixed(RtfBuffer *b, HRESULT *hr, ULONG type, const void *value)
{
    const ULONG width = tnef_fixed_width(type);
    if ((type & ~MV_FLAG) == PT_BOOLEAN) { /* 16 位元 */
        tnef_u16(b, hr, *(const unsigned short *)value ? 1 : 0);
    } else {
        tnef_bytes(b, hr, value, width);
    }
    tnef_pad(b, hr, width);
}

static HRESULT tnef_encode_message(Tnef *t, LPMESSAGE message, const TnefPlan *plan, RtfBuffer *out, TnefProblems *problems, ULONG depth);

/* 附件資料物件：內嵌訊息→巢狀 TNEF；ATTACH_OLE→複合文件位元組 */
static HRESULT tnef_object_bytes(Tnef *t, LPMAPIPROP attach, BOOL storage, RtfBuffer *out, TnefProblems *problems, ULONG depth)
{
    LPUNKNOWN unknown = NULL;
    HRESULT hr = attach->lpVtbl->OpenProperty(attach, PR_ATTACH_DATA_OBJ, storage ? &tnef_iid_storage : &tnef_iid_message, 0, 0, &unknown);
    if (FAILED(hr) || !unknown) return FAILED(hr) ? hr : MAPI_E_NOT_FOUND;
    if (!storage) {
        TnefPlan all = {0}; /* 內嵌訊息：全部屬性、收件者與附件，不套用外層的覆寫 */
        all.message.mode = TNEF_PROP_EXCLUDE;
        all.recipients = TRUE;
        hr = tnef_encode_message(t, (LPMESSAGE)unknown, &all, out, problems, depth + 1);
        unknown->lpVtbl->Release(unknown);
        return hr;
    }
    ILockBytes *bytes = NULL;
    IStorage *copy = NULL;
    hr = CreateILockBytesOnHGlobal(NULL, TRUE, &bytes);
    if (SUCCEEDED(hr))
        hr = StgCreateDocfileOnILockBytes(bytes, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, &copy);
    if (SUCCEEDED(hr)) hr = ((IStorage *)unknown)->lpVtbl->CopyTo((IStorage *)unknown, 0, NULL, NULL, copy);
    if (SUCCEEDED(hr)) hr = copy->lpVtbl->Commit(copy, STGC_DEFAULT);
    if (copy) copy->lpVtbl->Release(copy);
    STATSTG stat;
    if (SUCCEEDED(hr)) hr = bytes->lpVtbl->Stat(bytes, &stat, STATFLAG_NONAME);
    if (SUCCEEDED(hr) && stat.cbSize.QuadPart > TNEF_DATA_LIMIT) hr = MAPI_E_TOO_BIG;
    if (SUCCEEDED(hr)) hr = rtf_reserve(out, (ULONG)stat.cbSize.QuadPart);
    if (SUCCEEDED(hr)) {
        ULONG got = 0;
        const ULARGE_INTEGER start = {.QuadPart = 0};
        hr = bytes->lpVtbl->ReadAt(bytes, start, out->bytes + out->size, (ULONG)stat.cbSize.QuadPart, &got);
        if (SUCCEEDED(hr) && got != (ULONG)stat.cbSize.QuadPart) hr = STG_E_READFAULT;
        if (SUCCEEDED(hr)) out->size += got;
    }
    if (bytes) bytes->lpVtbl->Release(bytes);
    unknown->lpVtbl->Release(unknown);
    return hr;
}

/* 一個值的資料部分 */
static void tnef_put_value(RtfBuffer *b, HRESULT *hr, const SPropValue *p)
{
    const ULONG type = PROP_TYPE(p->ulPropTag), base = type & ~MV_FLAG;
    if (!(type & MV_FLAG)) {
        if (tnef_fixed_width(type)) {
            static const GUID none = {0};
            const void *data = type != PT_CLSID ? (const void *)&p->Value : p->Value.lpguid ? (const void *)p->Value.lpguid : (const void *)&none;
            tnef_put_fixed(b, hr, type, data);
            return;
        }
        const void *data = NULL;
        ULONG size = 0;
        if (type == PT_STRING8) {
            data = p->Value.lpszA ? p->Value.lpszA : "";
            size = (ULONG)lstrlenA(data) + 1;
        } else if (type == PT_UNICODE) {
            data = p->Value.lpszW ? p->Value.lpszW : L"";
            size = ((ULONG)lstrlenW(data) + 1) * (ULONG)sizeof(WCHAR);
        } else { /* PT_BINARY */
            data = p->Value.bin.lpb;
            size = p->Value.bin.lpb ? p->Value.bin.cb : 0;
        }
        tnef_u32(b, hr, 1);
        tnef_u32(b, hr, size);
        tnef_bytes(b, hr, data, size);
        tnef_pad(b, hr, size);
        return;
    }
    /* 各多值陣列的版面都是 { ULONG cValues; 指標 } */
    const ULONG count = p->Value.MVl.lpl ? p->Value.MVl.cValues : 0, width = tnef_fixed_width(base);
    tnef_u32(b, hr, count);
    for (ULONG i = 0; SUCCEEDED(*hr) && i < count; ++i) {
        if (width) {
            const BYTE *array = base == PT_CLSID ? (const BYTE *)p->Value.MVguid.lpguid : (const BYTE *)p->Value.MVl.lpl;
            tnef_put_fixed(b, hr, base, array + (SIZE_T)i * width);
            continue;
        }
        const void *data;
        ULONG size;
        if (base == PT_STRING8) {
            data = p->Value.MVszA.lppszA[i] ? p->Value.MVszA.lppszA[i] : "";
            size = (ULONG)lstrlenA(data) + 1;
        } else if (base == PT_UNICODE) {
            data = p->Value.MVszW.lppszW[i] ? p->Value.MVszW.lppszW[i] : L"";
            size = ((ULONG)lstrlenW(data) + 1) * (ULONG)sizeof(WCHAR);
        } else {
            data = p->Value.MVbin.lpbin[i].lpb;
            size = data ? p->Value.MVbin.lpbin[i].cb : 0;
        }
        tnef_u32(b, hr, size);
        tnef_bytes(b, hr, data, size);
        tnef_pad(b, hr, size);
    }
}

static BOOL tnef_encodable(ULONG type)
{
    const ULONG base = type & ~MV_FLAG;
    if (tnef_fixed_width(base)) return base != PT_ERROR || !(type & MV_FLAG);
    return base == PT_STRING8 || base == PT_UNICODE || base == PT_BINARY;
}

/* 屬性標頭（型別、ID，具名時加上名稱） */
static void tnef_put_tag(RtfBuffer *b, HRESULT *hr, ULONG tag, const MAPINAMEID *name)
{
    tnef_u16(b, hr, (WORD)PROP_TYPE(tag));
    tnef_u16(b, hr, (WORD)PROP_ID(tag));
    if (!name) return;
    tnef_bytes(b, hr, name->lpguid, sizeof(GUID));
    tnef_u32(b, hr, name->ulKind == MNID_STRING);
    if (name->ulKind == MNID_STRING) {
        const ULONG size = ((ULONG)lstrlenW(name->Kind.lpwstrName) + 1) * (ULONG)sizeof(WCHAR);
        tnef_u32(b, hr, size);
        tnef_bytes(b, hr, name->Kind.lpwstrName, size);
        tnef_pad(b, hr, size);
    } else {
        tnef_u32(b, hr, (ULONG)name->Kind.lID);
    }
}

/* 屬性清單：數量＋各屬性。object 用來取得具名屬性名稱；data_object 不為 NULL 時附加 PR_ATTACH_DATA_OBJ */
static HRESULT tnef_put_list(Tnef *t, LPMAPIPROP object, LPSPropValue *values, ULONG count, const RtfBuffer *data_object, BOOL storage,
                             RtfBuffer *out, TnefProblems *problems, ULONG component, ULONG attribute)
{
    /* 具名屬性的名稱一次取回 */
    LPSPropTagArray named = NULL;
    LPMAPINAMEID *names = NULL;
    ULONG name_count = 0, wanted = 0;
    for (ULONG i = 0; i < count; ++i) wanted += PROP_ID(values[i]->ulPropTag) >= 0x8000;
    HRESULT hr = S_OK;
    if (wanted && object) {
        hr = MAPIAllocateBuffer((ULONG)CbNewSPropTagArray(wanted), (void **)&named);
        if (SUCCEEDED(hr) && !named) hr = MAPI_E_NOT_ENOUGH_MEMORY;
        if (SUCCEEDED(hr)) {
            named->cValues = 0;
            for (ULONG i = 0; i < count; ++i)
                if (PROP_ID(values[i]->ulPropTag) >= 0x8000) named->aulPropTag[named->cValues++] = values[i]->ulPropTag;
            LPSPropTagArray inout = named;
            if (FAILED(object->lpVtbl->GetNamesFromIDs(object, &inout, NULL, 0, &name_count, &names)) || name_count != wanted) {
                if (names) MAPIFreeBuffer(names);
                names = NULL;
                name_count = 0;
            }
        }
        if (FAILED(hr)) return hr;
    }
    RtfBuffer body = {0};
    ULONG written = 0, named_index = 0;
    for (ULONG i = 0; SUCCEEDED(hr) && i < count; ++i) {
        const SPropValue *p = values[i];
        const MAPINAMEID *name = NULL;
        if (PROP_ID(p->ulPropTag) >= 0x8000) {
            name = names && named_index < name_count ? names[named_index] : NULL;
            ++named_index;
            if (!name || !name->lpguid || (name->ulKind == MNID_STRING && !name->Kind.lpwstrName)) {
                if (!tnef_problem(problems, component, attribute, p->ulPropTag, MAPI_E_NOT_FOUND)) hr = MAPI_E_NOT_ENOUGH_MEMORY;
                continue;
            }
        }
        if (!tnef_encodable(PROP_TYPE(p->ulPropTag))) {
            if (!tnef_problem(problems, component, attribute, p->ulPropTag, MAPI_E_BAD_VALUE)) hr = MAPI_E_NOT_ENOUGH_MEMORY;
            continue;
        }
        tnef_put_tag(&body, &hr, p->ulPropTag, name);
        tnef_put_value(&body, &hr, p);
        ++written;
    }
    if (SUCCEEDED(hr) && data_object) {
        tnef_put_tag(&body, &hr, PR_ATTACH_DATA_OBJ, NULL);
        tnef_u32(&body, &hr, 1);
        if (SUCCEEDED(hr) && data_object->size > TNEF_DATA_LIMIT - sizeof(GUID)) hr = MAPI_E_TOO_BIG;
        tnef_u32(&body, &hr, data_object->size + (ULONG)sizeof(GUID)); /* 大小含 IID，不含補齊 */
        tnef_bytes(&body, &hr, storage ? &tnef_iid_storage : &tnef_iid_message, sizeof(GUID));
        tnef_bytes(&body, &hr, data_object->bytes, data_object->size);
        tnef_pad(&body, &hr, data_object->size);
        ++written;
    }
    tnef_u32(out, &hr, written);
    tnef_bytes(out, &hr, body.bytes, body.size);
    CoTaskMemFree(body.bytes);
    if (names) MAPIFreeBuffer(names);
    if (named) MAPIFreeBuffer(named);
    (void)t;
    return hr;
}

/* ---------- 編碼：訊息、收件者與附件 ---------- */

/* UTF-16 轉成行程字碼頁（含結尾 NUL）。無法無損轉換時傳回 S_FALSE：不寫舊式屬性，封裝中仍有完整的 Unicode 值 */
static HRESULT tnef_narrow(const WCHAR *text, char **out, int *length)
{
    *out = NULL;
    *length = 0;
    const UINT acp = GetACP();
    const BOOL utf = acp == CP_UTF7 || acp == CP_UTF8; /* 這兩種字碼頁不接受旗標與預設字元參數 */
    const DWORD flags = utf ? 0 : WC_NO_BEST_FIT_CHARS;
    BOOL lossy = FALSE;
    const int n = WideCharToMultiByte(CP_ACP, flags, text, -1, NULL, 0, NULL, utf ? NULL : &lossy);
    if (n <= 0 || lossy) return S_FALSE;
    char *buffer = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)n);
    if (!buffer) return MAPI_E_NOT_ENOUGH_MEMORY;
    if (WideCharToMultiByte(CP_ACP, flags, text, -1, buffer, n, NULL, utf ? NULL : &lossy) != n || lossy) {
        HeapFree(GetProcessHeap(), 0, buffer);
        return S_FALSE;
    }
    *out = buffer;
    *length = n;
    return S_OK;
}

static void tnef_legacy_string(RtfBuffer *out, HRESULT *hr, BYTE level, ULONG att, const SPropValue *p)
{
    if (!p) return;
    if (PROP_TYPE(p->ulPropTag) == PT_STRING8) {
        if (p->Value.lpszA) tnef_attribute(out, hr, level, att, p->Value.lpszA, (ULONG)lstrlenA(p->Value.lpszA) + 1);
        return;
    }
    if (PROP_TYPE(p->ulPropTag) != PT_UNICODE || !p->Value.lpszW) return;
    char *text = NULL;
    int n = 0;
    const HRESULT got = tnef_narrow(p->Value.lpszW, &text, &n);
    if (FAILED(got)) {
        if (SUCCEEDED(*hr)) *hr = got;
        return;
    }
    if (got == S_OK) tnef_attribute(out, hr, level, att, text, (ULONG)n);
    HeapFree(GetProcessHeap(), 0, text);
}

static void tnef_legacy_date(RtfBuffer *out, HRESULT *hr, BYTE level, ULONG att, const SPropValue *p)
{
    BYTE dtr[14];
    if (p && PROP_TYPE(p->ulPropTag) == PT_SYSTIME && tnef_dtr(&p->Value.ft, dtr)) tnef_attribute(out, hr, level, att, dtr, sizeof(dtr));
}

static void tnef_header(Tnef *t, RtfBuffer *out, HRESULT *hr)
{
    tnef_u32(out, hr, TNEF_SIGNATURE);
    tnef_u16(out, hr, t->key);
    const BYTE version[4] = {0, 0, 1, 0};
    tnef_attribute(out, hr, LVL_MESSAGE, attTnefVersion, version, 4);
    BYTE codepage[8] = {0};
    const ULONG acp = GetACP();
    codepage[0] = (BYTE)acp;
    codepage[1] = (BYTE)(acp >> 8);
    codepage[2] = (BYTE)(acp >> 16);
    codepage[3] = (BYTE)(acp >> 24);
    tnef_attribute(out, hr, LVL_MESSAGE, attOemCodepage, codepage, 8);
}

/* 訊息層的舊式屬性 */
static void tnef_legacy_message(Tnef *t, const TnefValues *v, RtfBuffer *out, HRESULT *hr)
{
    if (t->flags & TNEF_PURE) return;
    const SPropValue *klass = tnef_find(v, PR_MESSAGE_CLASS_A);
    if (klass) {
        char *converted = NULL;
        const char *name = NULL;
        if (PROP_TYPE(klass->ulPropTag) == PT_STRING8) {
            name = klass->Value.lpszA;
        } else if (PROP_TYPE(klass->ulPropTag) == PT_UNICODE && klass->Value.lpszW) {
            int n = 0;
            const HRESULT got = tnef_narrow(klass->Value.lpszW, &converted, &n);
            if (FAILED(got) && SUCCEEDED(*hr)) *hr = got;
            name = converted; /* S_FALSE（無法無損轉換）時為 NULL：不寫舊式類別 */
        }
        if (name && name[0]) {
            const char *legacy = tnef_class_map(name, 0);
            tnef_attribute(out, hr, LVL_MESSAGE, attMessageClass, legacy, (ULONG)lstrlenA(legacy) + 1);
        }
        HeapFree(GetProcessHeap(), 0, converted);
    }
    tnef_legacy_string(out, hr, LVL_MESSAGE, attSubject, tnef_find(v, PR_SUBJECT_A));
    tnef_legacy_date(out, hr, LVL_MESSAGE, attDateSent, tnef_find(v, PR_CLIENT_SUBMIT_TIME));
    tnef_legacy_date(out, hr, LVL_MESSAGE, attDateRecd, tnef_find(v, PR_MESSAGE_DELIVERY_TIME));
    tnef_legacy_date(out, hr, LVL_MESSAGE, attDateModified, tnef_find(v, PR_LAST_MODIFICATION_TIME));
    const SPropValue *importance = tnef_find(v, PR_IMPORTANCE);
    if (importance && PROP_TYPE(importance->ulPropTag) == PT_LONG) {
        const WORD priority = importance->Value.l == IMPORTANCE_HIGH ? prioHigh : importance->Value.l == IMPORTANCE_LOW ? prioLow : prioNorm;
        const BYTE data[2] = {(BYTE)priority, 0};
        tnef_attribute(out, hr, LVL_MESSAGE, attPriority, data, 2);
    }
    const SPropValue *flags = tnef_find(v, PR_MESSAGE_FLAGS);
    if (flags && PROP_TYPE(flags->ulPropTag) == PT_LONG) {
        const ULONG f = (ULONG)flags->Value.l;
        const BYTE status = (BYTE)((f & MSGFLAG_READ ? fmsRead : 0) | (f & MSGFLAG_HASATTACH ? fmsHasAttach : 0) |
                                   (f & MSGFLAG_SUBMIT ? fmsSubmitted : 0) | (f & MSGFLAG_UNSENT ? fmsLocal : 0) |
                                   (f & MSGFLAG_UNMODIFIED ? 0 : fmsModified));
        tnef_attribute(out, hr, LVL_MESSAGE, attMessageStatus, &status, 1);
    }
    tnef_legacy_string(out, hr, LVL_MESSAGE, attBody, tnef_find(v, PR_BODY_A));
}

static HRESULT tnef_encode_recipients(Tnef *t, LPMESSAGE message, LPMAPITABLE table, RtfBuffer *out, TnefProblems *problems)
{
    BOOL own = FALSE;
    HRESULT hr = S_OK;
    if (!table) {
        hr = message->lpVtbl->GetRecipientTable(message, MAPI_UNICODE, &table);
        if (FAILED(hr)) return hr;
        own = TRUE;
        LPSPropTagArray columns = NULL;
        if (SUCCEEDED(table->lpVtbl->QueryColumns(table, TBL_ALL_COLUMNS, &columns)) && columns) {
            table->lpVtbl->SetColumns(table, columns, 0);
            MAPIFreeBuffer(columns);
        }
    }
    if (own) hr = table->lpVtbl->SeekRow(table, BOOKMARK_BEGINNING, 0, NULL); /* 呼叫端的表格從目前位置讀 */
    RtfBuffer rows = {0};
    ULONG row_count = 0;
    for (;;) {
        LPSRowSet set = NULL;
        if (SUCCEEDED(hr)) hr = table->lpVtbl->QueryRows(table, 64, 0, &set);
        if (FAILED(hr) || !set) break;
        const ULONG got = set->cRows;
        for (ULONG r = 0; SUCCEEDED(hr) && r < got; ++r) {
            LPSRow row = &set->aRow[r];
            LPSPropValue *order = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)(row->cValues ? row->cValues : 1) * sizeof(LPSPropValue));
            if (!order) {
                hr = MAPI_E_NOT_ENOUGH_MEMORY;
                break;
            }
            ULONG n = 0;
            for (ULONG k = 0; k < row->cValues; ++k) {
                const ULONG tag = row->lpProps[k].ulPropTag;
                if (PROP_TYPE(tag) == PT_ERROR || PROP_TYPE(tag) == PT_NULL || tag == PR_ROWID || tag == PR_INSTANCE_KEY) continue;
                order[n++] = &row->lpProps[k];
            }
            hr = tnef_put_list(t, (LPMAPIPROP)message, order, n, NULL, FALSE, &rows, problems, 0, attRecipTable);
            HeapFree(GetProcessHeap(), 0, order);
            ++row_count;
        }
        FreeProws(set);
        if (!got) break;
    }
    if (own) table->lpVtbl->Release(table);
    RtfBuffer data = {0};
    tnef_u32(&data, &hr, row_count);
    tnef_bytes(&data, &hr, rows.bytes, rows.size);
    tnef_attribute(out, &hr, LVL_MESSAGE, attRecipTable, data.bytes, data.size);
    CoTaskMemFree(rows.bytes);
    CoTaskMemFree(data.bytes);
    return hr;
}

/* CONTAINED 指定的附件選擇；沒有指定傳回 NULL */
static const TnefSelect *tnef_contained_select(const TnefPlan *plan, ULONG number)
{
    for (ULONG i = 0; i < plan->contained_count; ++i)
        if (plan->contained[i].element == number) return &plan->contained[i].select;
    return NULL;
}

/* 附件的方法與呈現位置：取自附件本身（SetProps 的覆寫值優先），不受 AddProps／lpPropList 的屬性選擇影響。
   只用於 RENDDATA、attAttachData 與資料物件的介面，不加入輸出清單。 */
static void tnef_attach_shape(const TnefPlan *plan, LPATTACH attach, ULONG number, LONG *kind, ULONG *position)
{
    *kind = (LONG)ATTACH_BY_VALUE;
    *position = 0xffffffffu;
    SizedSPropTagArray(2, tags) = {2, {PR_ATTACH_METHOD, PR_RENDERING_POSITION}};
    ULONG count = 0;
    LPSPropValue values = NULL;
    if (SUCCEEDED(attach->lpVtbl->GetProps(attach, (LPSPropTagArray)&tags, 0, &count, &values)) && values) {
        for (ULONG i = 0; i < count; ++i) {
            if (values[i].ulPropTag == PR_ATTACH_METHOD) *kind = values[i].Value.l;
            else if (values[i].ulPropTag == PR_RENDERING_POSITION) *position = (ULONG)values[i].Value.l;
        }
    }
    if (values) MAPIFreeBuffer(values);
    for (ULONG i = 0; i < plan->override_count; ++i) { /* 後加入的覆寫值取代先前的（與 tnef_collect 相同） */
        const TnefOverride *o = &plan->overrides[i];
        if (!tnef_override_applies(o, number, FALSE)) continue;
        for (ULONG k = 0; k < o->count; ++k) {
            if (o->values[k].ulPropTag == PR_ATTACH_METHOD) *kind = o->values[k].Value.l;
            else if (o->values[k].ulPropTag == PR_RENDERING_POSITION) *position = (ULONG)o->values[k].Value.l;
        }
    }
}

/* 一個附件群組：attAttachRendData、舊式屬性、attAttachment */
static HRESULT tnef_encode_attachment(Tnef *t, const TnefPlan *plan, LPMESSAGE message, ULONG number, const TnefSelect *select,
                                      RtfBuffer *out, TnefProblems *problems, ULONG depth)
{
    LPATTACH attach = NULL;
    HRESULT hr = message->lpVtbl->OpenAttach(message, number, NULL, 0, &attach);
    if (FAILED(hr)) return tnef_problem(problems, number, attAttachment, 0, hr) ? S_OK : MAPI_E_NOT_ENOUGH_MEMORY;
    TnefValues v;
    hr = tnef_collect(plan, (LPMAPIPROP)attach, select, number, FALSE, &v);
    LONG kind;
    ULONG position;
    tnef_attach_shape(plan, attach, number, &kind, &position);
    RENDDATA rend = {kind == (LONG)ATTACH_OLE ? atypOle : atypFile, position, 0, 0, 0};
    tnef_attribute(out, &hr, LVL_ATTACHMENT, attAttachRenddata, &rend, sizeof(rend));
    if (SUCCEEDED(hr) && !(t->flags & TNEF_PURE)) {
        const SPropValue *title = tnef_find(&v, PR_ATTACH_LONG_FILENAME_A); /* 長檔名優先，沒有時用 8.3 檔名 */
        if (!title || (PROP_TYPE(title->ulPropTag) != PT_STRING8 && PROP_TYPE(title->ulPropTag) != PT_UNICODE)) title = tnef_find(&v, PR_ATTACH_FILENAME_A);
        tnef_legacy_string(out, &hr, LVL_ATTACHMENT, attAttachTitle, title);
        /* attAttachData 只表示 ATTACH_BY_VALUE 的檔案內容；其他附件方法的資料留在 attAttachment 的封裝中 */
        const SPropValue *data = kind == (LONG)ATTACH_BY_VALUE ? tnef_find(&v, PR_ATTACH_DATA_BIN) : NULL;
        if (data && PROP_TYPE(data->ulPropTag) == PT_BINARY && (data->Value.bin.lpb || !data->Value.bin.cb)) {
            tnef_attribute(out, &hr, LVL_ATTACHMENT, attAttachData, data->Value.bin.lpb, data->Value.bin.cb);
            tnef_values_drop(&v, PROP_ID(PR_ATTACH_DATA_BIN)); /* 舊式屬性無損，不在封裝中重複 */
        }
        tnef_legacy_date(out, &hr, LVL_ATTACHMENT, attAttachCreateDate, tnef_find(&v, PR_CREATION_TIME));
        tnef_legacy_date(out, &hr, LVL_ATTACHMENT, attAttachModifyDate, tnef_find(&v, PR_LAST_MODIFICATION_TIME));
        tnef_legacy_string(out, &hr, LVL_ATTACHMENT, attAttachTransportFilename, tnef_find(&v, PR_ATTACH_TRANSPORT_NAME_A));
    }
    RtfBuffer object = {0}, list = {0};
    BOOL has_object = FALSE;
    if (SUCCEEDED(hr) && v.has_object && depth >= TNEF_DEPTH_LIMIT) { /* 巢狀太深：不輸出資料物件，記一筆問題 */
        if (!tnef_problem(problems, number, attAttachment, PR_ATTACH_DATA_OBJ, MAPI_E_TOO_COMPLEX)) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    } else if (SUCCEEDED(hr) && v.has_object) {
        const HRESULT got = tnef_object_bytes(t, (LPMAPIPROP)attach, kind == (LONG)ATTACH_OLE, &object, problems, depth);
        if (FAILED(got)) hr = tnef_problem(problems, number, attAttachment, PR_ATTACH_DATA_OBJ, got) ? S_OK : MAPI_E_NOT_ENOUGH_MEMORY;
        else has_object = TRUE;
    }
    if (SUCCEEDED(hr)) hr = tnef_put_list(t, (LPMAPIPROP)attach, v.order, v.order_count, has_object ? &object : NULL, kind == (LONG)ATTACH_OLE, &list,
                                          problems, number, attAttachment);
    tnef_attribute(out, &hr, LVL_ATTACHMENT, attAttachment, list.bytes, list.size);
    CoTaskMemFree(object.bytes);
    CoTaskMemFree(list.bytes);
    tnef_values_free(&v);
    attach->lpVtbl->Release(attach);
    return hr;
}

/* 附件編號清單（依 PR_ATTACH_NUM 排序），行程堆積 */
static HRESULT tnef_attachment_numbers(LPMESSAGE message, ULONG **numbers, ULONG *count)
{
    *numbers = NULL;
    *count = 0;
    LPMAPITABLE table = NULL;
    HRESULT hr = message->lpVtbl->GetAttachmentTable(message, 0, &table);
    if (FAILED(hr)) return hr;
    SizedSPropTagArray(1, columns) = {1, {PR_ATTACH_NUM}};
    hr = table->lpVtbl->SetColumns(table, (LPSPropTagArray)(void *)&columns, 0);
    ULONG capacity = 0;
    for (;;) {
        LPSRowSet set = NULL;
        if (SUCCEEDED(hr)) hr = table->lpVtbl->QueryRows(table, 64, 0, &set);
        if (FAILED(hr) || !set) break;
        const ULONG got = set->cRows;
        for (ULONG r = 0; SUCCEEDED(hr) && r < got; ++r) {
            const SPropValue *p = set->aRow[r].cValues ? &set->aRow[r].lpProps[0] : NULL;
            if (!p || p->ulPropTag != PR_ATTACH_NUM) continue;
            if (!prop_grow((void **)numbers, &capacity, *count + 1, sizeof(ULONG))) hr = MAPI_E_NOT_ENOUGH_MEMORY;
            else (*numbers)[(*count)++] = (ULONG)p->Value.l;
        }
        FreeProws(set);
        if (!got) break;
    }
    table->lpVtbl->Release(table);
    for (ULONG i = 1; SUCCEEDED(hr) && i < *count; ++i) {
        const ULONG value = (*numbers)[i];
        ULONG k = i;
        while (k && (*numbers)[k - 1] > value) {
            (*numbers)[k] = (*numbers)[k - 1];
            --k;
        }
        (*numbers)[k] = value;
    }
    if (FAILED(hr)) {
        HeapFree(GetProcessHeap(), 0, *numbers);
        *numbers = NULL;
        *count = 0;
    }
    return hr;
}

/* 編碼全部附件：訊息選取了 PR_MESSAGE_ATTACHMENTS，或以 TNEF_PROP_ATTACHMENTS_ONLY 選取過附件屬性 */
static BOOL tnef_all_attachments(const TnefPlan *plan)
{
    return plan->attachments_explicit || tnef_selected(&plan->message, PR_MESSAGE_ATTACHMENTS);
}

/* 訊息層屬性（不含標頭）：舊式屬性、收件者、attMAPIProps */
static HRESULT tnef_encode_message_level(Tnef *t, LPMESSAGE message, const TnefPlan *plan, const TnefSelect *select, RtfBuffer *out,
                                         TnefProblems *problems)
{
    TnefValues v;
    HRESULT hr = tnef_collect(plan, (LPMAPIPROP)message, select, 0, TRUE, &v);
    if (FAILED(hr)) return hr;
    tnef_legacy_message(t, &v, out, &hr);
    if (SUCCEEDED(hr) && (plan->recipients || plan->recipient_table || tnef_selected(select, PR_MESSAGE_RECIPIENTS)))
        hr = tnef_encode_recipients(t, message, plan->recipient_table, out, problems);
    if (SUCCEEDED(hr) && v.order_count) {
        RtfBuffer list = {0};
        hr = tnef_put_list(t, (LPMAPIPROP)message, v.order, v.order_count, NULL, FALSE, &list, problems, 0, attMAPIProps);
        tnef_attribute(out, &hr, LVL_MESSAGE, attMAPIProps, list.bytes, list.size);
        CoTaskMemFree(list.bytes);
    }
    tnef_values_free(&v);
    return hr;
}

static HRESULT tnef_encode_message(Tnef *t, LPMESSAGE message, const TnefPlan *plan, RtfBuffer *out, TnefProblems *problems, ULONG depth)
{
    HRESULT hr = S_OK;
    tnef_header(t, out, &hr);
    if (SUCCEEDED(hr)) hr = tnef_encode_message_level(t, message, plan, &plan->message, out, problems);
    if (SUCCEEDED(hr) && (plan->contained_count || tnef_all_attachments(plan))) {
        ULONG *numbers = NULL, count = 0;
        hr = tnef_attachment_numbers(message, &numbers, &count);
        const BOOL all = tnef_all_attachments(plan);
        const TnefSelect every = {TNEF_PROP_EXCLUDE, NULL, 0, 0};
        for (ULONG i = 0; SUCCEEDED(hr) && i < count; ++i) {
            const TnefSelect *select = tnef_contained_select(plan, numbers[i]);
            if (!select) {
                if (!all) continue;
                select = plan->attachments.mode ? &plan->attachments : &every;
            }
            hr = tnef_encode_attachment(t, plan, message, numbers[i], select, out, problems, depth);
        }
        HeapFree(GetProcessHeap(), 0, numbers);
    }
    return hr;
}

static HRESULT tnef_flush(Tnef *t, const RtfBuffer *data) { return data->size ? rtf_write_all(t->stream, data->bytes, data->size) : S_OK; }

/* ---------- 解碼 ---------- */

typedef struct TnefReader {
    const BYTE *data;
    ULONG size, at;
} TnefReader;

static BOOL tnef_take(TnefReader *r, ULONG n, const BYTE **out)
{
    if (n > r->size - r->at) return FALSE;
    *out = r->data + r->at;
    r->at += n;
    return TRUE;
}

static BOOL tnef_take32(TnefReader *r, ULONG *v)
{
    const BYTE *p;
    if (!tnef_take(r, 4, &p)) return FALSE;
    *v = tnef_get32(p);
    return TRUE;
}

static BOOL tnef_skip_pad(TnefReader *r, ULONG size)
{
    const BYTE *p;
    return !(size & 3) || tnef_take(r, 4 - (size & 3), &p);
}

enum { TNEF_OBJECT_NONE, TNEF_OBJECT_MESSAGE, TNEF_OBJECT_STORAGE, TNEF_OBJECT_STREAM, TNEF_OBJECT_OTHER };

typedef struct TnefObjectValue {
    const BYTE *data; /* 不含 IID */
    ULONG size;
    ULONG kind;       /* TNEF_OBJECT_*：依值開頭的介面 IID */
} TnefObjectValue;

/* ANSI 位元組（到第一個 NUL 或 size 為止）依字碼頁轉成 UTF-16（行程堆積，含結尾 NUL） */
static HRESULT tnef_wide_text(const BYTE *text, ULONG size, UINT codepage, WCHAR **out, ULONG *chars)
{
    *out = NULL;
    *chars = 0;
    ULONG n = 0;
    while (n < size && text[n]) ++n;
    if (n > (ULONG)INT32_MAX) return MAPI_E_CORRUPT_DATA;
    const int count = n ? MultiByteToWideChar(codepage, 0, (const char *)text, (int)n, NULL, 0) : 0;
    if (n && count <= 0) return MAPI_E_CORRUPT_DATA;
    WCHAR *wide = HeapAlloc(GetProcessHeap(), 0, ((SIZE_T)count + 1) * sizeof(WCHAR));
    if (!wide) return MAPI_E_NOT_ENOUGH_MEMORY;
    if (count && MultiByteToWideChar(codepage, 0, (const char *)text, (int)n, wide, count) != count) {
        HeapFree(GetProcessHeap(), 0, wide);
        return MAPI_E_CORRUPT_DATA;
    }
    wide[count] = 0;
    *out = wide;
    *chars = (ULONG)count;
    return S_OK;
}

/* 同上，但配置在 root 的 MAPIAllocateMore 鏈上 */
static HRESULT tnef_wide_more(const BYTE *text, ULONG size, UINT codepage, void *root, WCHAR **out)
{
    WCHAR *wide = NULL;
    ULONG chars = 0;
    HRESULT hr = tnef_wide_text(text, size, codepage, &wide, &chars);
    if (FAILED(hr)) return hr;
    ULONG bytes;
    if (!product(chars + 1, (ULONG)sizeof(WCHAR), &bytes)) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    if (SUCCEEDED(hr)) hr = MAPIAllocateMore(bytes, root, (void **)out);
    if (SUCCEEDED(hr)) copy_bytes((BYTE *)*out, (const BYTE *)wide, bytes);
    HeapFree(GetProcessHeap(), 0, wide);
    return hr;
}

/* 解析屬性清單成 SPropValue（MAPIAllocateBuffer 單一根）；具名屬性以 target 的 GetIDsFromNames(MAPI_CREATE) 取得 ID。
   select 不為 NULL 時只留選取者。PR_ATTACH_DATA_OBJ 以 object 傳回（指向 data）；consumed 為清單用掉的位元組數。
   codepage 不為 0 時（attOemCodepage 與行程字碼頁不同），PT_STRING8／PT_MV_STRING8 依該字碼頁轉成 PT_UNICODE／PT_MV_UNICODE。
   清單損毀時記一筆問題並傳回 S_FALSE。 */
static HRESULT tnef_parse_list(const BYTE *data, ULONG size, LPMAPIPROP target, const TnefSelect *select, LPSPropValue *out, ULONG *out_count,
                               TnefObjectValue *object, ULONG *consumed, TnefProblems *problems, ULONG component, ULONG attribute,
                               UINT codepage)
{
    *out = NULL;
    *out_count = 0;
    if (consumed) *consumed = 0;
    if (object) *object = (TnefObjectValue){NULL, 0, TNEF_OBJECT_NONE};
    TnefReader r = {data, size, 0};
    ULONG count;
    ULONG root_bytes;
    /* 讀不到屬性數、屬性數超過資料可容納的數量（每個屬性至少 8 位元組：標籤＋補齊後的值或長度）或配置大小溢位：
       與清單中途損毀相同，停止這個清單並記一筆問題 */
    if (!tnef_take32(&r, &count) || count > (size - 4) / 8 || !product(count ? count : 1, (ULONG)sizeof(SPropValue), &root_bytes))
        return tnef_problem(problems, component, attribute, 0, MAPI_E_UNABLE_TO_COMPLETE) ? S_FALSE : MAPI_E_NOT_ENOUGH_MEMORY;
    LPSPropValue values = NULL;
    HRESULT hr = MAPIAllocateBuffer(root_bytes, (void **)&values);
    if (SUCCEEDED(hr) && !values) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    if (FAILED(hr)) return hr;
    ULONG n = 0;
    for (ULONG i = 0; SUCCEEDED(hr) && i < count; ++i) {
        const BYTE *p;
        if (!tnef_take(&r, 4, &p)) {
            hr = MAPI_E_CORRUPT_DATA;
            break;
        }
        ULONG type = tnef_get16(p);
        ULONG id = tnef_get16(p + 2);
        if (id >= 0x8000) { /* 具名屬性 */
            const BYTE *guid;
            ULONG kind, key;
            if (!tnef_take(&r, sizeof(GUID), &guid) || !tnef_take32(&r, &kind) || !tnef_take32(&r, &key) || kind > 1) {
                hr = MAPI_E_CORRUPT_DATA;
                break;
            }
            GUID set;
            copy_bytes((BYTE *)&set, guid, sizeof(GUID));
            MAPINAMEID name = {&set, kind ? MNID_STRING : MNID_ID, {.lID = (LONG)key}};
            WCHAR *text = NULL;
            if (kind) {
                const BYTE *chars;
                if (key > TNEF_DATA_LIMIT || !tnef_take(&r, key, &chars) || !tnef_skip_pad(&r, key)) {
                    hr = MAPI_E_CORRUPT_DATA;
                    break;
                }
                text = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)key + sizeof(WCHAR));
                if (!text) {
                    hr = MAPI_E_NOT_ENOUGH_MEMORY;
                    break;
                }
                copy_bytes((BYTE *)text, chars, key & ~1u);
                text[key / 2] = 0;
                name.Kind.lpwstrName = text;
            }
            LPMAPINAMEID names[1] = {&name};
            LPSPropTagArray ids = NULL;
            const HRESULT got = target ? target->lpVtbl->GetIDsFromNames(target, 1, names, MAPI_CREATE, &ids) : MAPI_E_NO_SUPPORT;
            HeapFree(GetProcessHeap(), 0, text);
            if (SUCCEEDED(got) && ids && ids->cValues == 1 && PROP_TYPE(ids->aulPropTag[0]) != PT_ERROR) id = PROP_ID(ids->aulPropTag[0]);
            else id = 0; /* 取不到 ID：解析後略過 */
            if (ids) MAPIFreeBuffer(ids);
        }
        const ULONG tag = PROP_TAG(type, id), base = type & ~MV_FLAG;
        SPropValue *v = &values[n];
        v->ulPropTag = tag;
        v->dwAlignPad = 0;
        v->Value.li.QuadPart = 0;
        const ULONG width = tnef_fixed_width(base);
        BOOL keep = id != 0 && (!select || tnef_selected(select, tag));
        if (!(type & MV_FLAG) && width) {
            if (!tnef_take(&r, width, &p) || !tnef_skip_pad(&r, width)) {
                hr = MAPI_E_CORRUPT_DATA;
                break;
            }
            if (base == PT_BOOLEAN) v->Value.b = tnef_get16(p) ? 1 : 0;
            else if (base == PT_CLSID) {
                hr = MAPIAllocateMore(sizeof(GUID), values, (void **)&v->Value.lpguid);
                if (SUCCEEDED(hr)) copy_bytes((BYTE *)v->Value.lpguid, p, sizeof(GUID));
            } else copy_bytes((BYTE *)&v->Value, p, width);
        } else if (base == PT_STRING8 || base == PT_UNICODE || base == PT_BINARY || base == PT_OBJECT || width) {
            ULONG values_count;
            if (!tnef_take32(&r, &values_count) || values_count > (r.size - r.at) / 4) { /* 每個值至少 4 位元組 */
                hr = MAPI_E_CORRUPT_DATA;
                break;
            }
            if (!(type & MV_FLAG) && values_count != 1) {
                hr = MAPI_E_CORRUPT_DATA;
                break;
            }
            const ULONG slot = width ? width : base == PT_BINARY ? (ULONG)sizeof(SBinary) : (ULONG)sizeof(void *);
            BYTE *array = NULL;
            if (type & MV_FLAG) {
                ULONG array_bytes;
                if (!product(values_count ? values_count : 1, slot, &array_bytes)) {
                    hr = MAPI_E_CORRUPT_DATA;
                    break;
                }
                hr = MAPIAllocateMore(array_bytes, values, (void **)&array);
                v->Value.MVl.cValues = values_count;
                v->Value.MVl.lpl = (LONG *)(void *)array;
            }
            for (ULONG k = 0; SUCCEEDED(hr) && k < values_count; ++k) {
                if (width) {
                    if (!tnef_take(&r, width, &p) || !tnef_skip_pad(&r, width)) {
                        hr = MAPI_E_CORRUPT_DATA;
                        break;
                    }
                    copy_bytes(array + (SIZE_T)k * slot, p, width);
                    continue;
                }
                ULONG bytes;
                if (!tnef_take32(&r, &bytes) || !tnef_take(&r, bytes, &p) || !tnef_skip_pad(&r, bytes)) {
                    hr = MAPI_E_CORRUPT_DATA;
                    break;
                }
                if (base == PT_OBJECT) {
                    if (bytes < sizeof(GUID)) {
                        hr = MAPI_E_CORRUPT_DATA;
                        break;
                    }
                    if (object && id == MSG_DATA_OBJ_ID) {
                        GUID iid;
                        copy_bytes((BYTE *)&iid, p, sizeof(GUID));
                        const ULONG kind = storage_iid(&iid, 0x00020307) ? TNEF_OBJECT_MESSAGE
                                           : storage_iid(&iid, 0x0000000b) ? TNEF_OBJECT_STORAGE
                                           : storage_iid(&iid, 0x0000000c) ? TNEF_OBJECT_STREAM
                                                                           : TNEF_OBJECT_OTHER;
                        *object = (TnefObjectValue){p + sizeof(GUID), bytes - (ULONG)sizeof(GUID), kind};
                    }
                    keep = FALSE;
                    continue;
                }
                if (base == PT_STRING8 && codepage) {
                    WCHAR *wide = NULL;
                    hr = tnef_wide_more(p, bytes, codepage, values, &wide);
                    if (FAILED(hr)) break;
                    if (type & MV_FLAG) ((void **)(void *)array)[k] = wide;
                    else v->Value.lpszW = wide;
                    continue;
                }
                if (bytes > UINT32_MAX - 4) {
                    hr = MAPI_E_CORRUPT_DATA;
                    break;
                }
                BYTE *copy = NULL;
                hr = MAPIAllocateMore(bytes + 4, values, (void **)&copy); /* 奇數長度的 UTF-16 也有完整的結尾 */
                if (FAILED(hr)) break;
                copy_bytes(copy, p, bytes);
                copy[bytes] = copy[bytes + 1] = copy[bytes + 2] = copy[bytes + 3] = 0;
                if (!(type & MV_FLAG)) {
                    if (base == PT_BINARY) {
                        v->Value.bin.cb = bytes;
                        v->Value.bin.lpb = copy;
                    } else {
                        v->Value.lpszA = (LPSTR)copy; /* 與 lpszW 同位置 */
                    }
                } else if (base == PT_BINARY) {
                    ((SBinary *)(void *)array)[k].cb = bytes;
                    ((SBinary *)(void *)array)[k].lpb = copy;
                } else {
                    ((void **)(void *)array)[k] = copy;
                }
            }
            if (SUCCEEDED(hr) && base == PT_STRING8 && codepage) v->ulPropTag = PROP_TAG((type & MV_FLAG) | PT_UNICODE, id);
        } else {
            hr = MAPI_E_CORRUPT_DATA; /* 未知型別無法得知長度 */
            break;
        }
        if (FAILED(hr)) break;
        if (keep && base != PT_OBJECT) ++n;
    }
    if (FAILED(hr)) {
        MAPIFreeBuffer(values);
        if (object) *object = (TnefObjectValue){NULL, 0, TNEF_OBJECT_NONE};
        if (hr == MAPI_E_CORRUPT_DATA) /* 停止這個清單，記一筆問題 */
            return tnef_problem(problems, component, attribute, 0, MAPI_E_UNABLE_TO_COMPLETE) ? S_FALSE : MAPI_E_NOT_ENOUGH_MEMORY;
        return hr;
    }
    *out = values;
    *out_count = n;
    if (consumed) *consumed = r.at;
    return S_OK;
}

/* 寫入屬性並把個別失敗記成問題 */
static HRESULT tnef_apply(LPMAPIPROP target, LPSPropValue values, ULONG count, TnefProblems *problems, ULONG component, ULONG attribute)
{
    if (!count) return S_OK;
    LPSPropProblemArray failures = NULL;
    HRESULT hr = target->lpVtbl->SetProps(target, count, values, &failures);
    if (FAILED(hr)) {
        for (ULONG i = 0; i < count; ++i)
            if (!tnef_problem(problems, component, attribute, values[i].ulPropTag, hr)) return MAPI_E_NOT_ENOUGH_MEMORY;
        return S_OK;
    }
    if (failures) {
        for (ULONG i = 0; SUCCEEDED(hr) && i < failures->cProblem; ++i)
            if (!tnef_problem(problems, component, attribute, failures->aProblem[i].ulPropTag, failures->aProblem[i].scode)) hr = MAPI_E_NOT_ENOUGH_MEMORY;
        MAPIFreeBuffer(failures);
    }
    return SUCCEEDED(hr) ? S_OK : hr;
}

static HRESULT tnef_apply_one(LPMAPIPROP target, const SPropValue *value, const TnefSelect *select, TnefProblems *problems, ULONG component, ULONG attribute)
{
    if (select && !tnef_selected(select, value->ulPropTag)) return S_OK;
    return tnef_apply(target, (LPSPropValue)value, 1, problems, component, attribute);
}

static HRESULT tnef_decode_stream(Tnef *t, LPMESSAGE message, const BYTE *data, ULONG size, const TnefSelect *select, TnefProblems *problems, ULONG depth,
                                  ULONG *effects);

enum { TNEF_EFFECT_RECIPIENTS = 1, TNEF_EFFECT_ATTACHMENTS = 2 }; /* 已經改動目的訊息的部分（失敗時也要記住，避免重複建立） */

/* 附件資料物件：巢狀 TNEF 寫入內嵌訊息、複合文件位元組複製到附件儲存體，或 IStream 內容寫成 PR_ATTACH_DATA_BIN */
static HRESULT tnef_decode_object(Tnef *t, LPATTACH attach, const TnefObjectValue *object, ULONG number, TnefProblems *problems, ULONG depth)
{
    if (object->kind == TNEF_OBJECT_OTHER) /* 其他介面的資料物件無法還原 */
        return tnef_problem(problems, number, attAttachment, PR_ATTACH_DATA_OBJ, MAPI_E_NO_SUPPORT) ? S_OK : MAPI_E_NOT_ENOUGH_MEMORY;
    LPUNKNOWN unknown = NULL;
    HRESULT hr;
    if (object->kind == TNEF_OBJECT_STREAM) {
        /* 以串流寫入（大型資料不經 SetProps）；附件不支援串流時改用 SetProps */
        hr = attach->lpVtbl->OpenProperty(attach, PR_ATTACH_DATA_BIN, &tnef_iid_stream, STGM_READWRITE, MAPI_CREATE | MAPI_MODIFY, &unknown);
        if (SUCCEEDED(hr) && unknown) {
            hr = rtf_write_all((IStream *)unknown, object->data, object->size);
            if (SUCCEEDED(hr)) hr = ((IStream *)unknown)->lpVtbl->Commit((IStream *)unknown, STGC_DEFAULT);
        } else {
            SPropValue value = {PR_ATTACH_DATA_BIN, 0, {.bin = {object->size, (LPBYTE)object->data}}};
            hr = attach->lpVtbl->SetProps(attach, 1, &value, NULL);
        }
    } else {
        hr = attach->lpVtbl->OpenProperty(attach, PR_ATTACH_DATA_OBJ, object->kind == TNEF_OBJECT_STORAGE ? &tnef_iid_storage : &tnef_iid_message,
                                          STGM_READWRITE, MAPI_CREATE | MAPI_MODIFY, &unknown);
        if (SUCCEEDED(hr) && !unknown) hr = MAPI_E_NO_SUPPORT;
    }
    if (SUCCEEDED(hr) && object->kind == TNEF_OBJECT_MESSAGE) {
        const TnefSelect every = {TNEF_PROP_EXCLUDE, NULL, 0, 0};
        LPMESSAGE embedded = (LPMESSAGE)unknown;
        hr = depth < TNEF_DEPTH_LIMIT ? tnef_decode_stream(t, embedded, object->data, object->size, &every, problems, depth + 1, NULL) : MAPI_E_TOO_COMPLEX;
        if (SUCCEEDED(hr)) hr = embedded->lpVtbl->SaveChanges(embedded, 0);
    } else if (SUCCEEDED(hr) && object->kind == TNEF_OBJECT_STORAGE) {
        ILockBytes *bytes = NULL;
        IStorage *source = NULL;
        HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, object->size ? object->size : 1);
        BYTE *raw = memory ? GlobalLock(memory) : NULL;
        if (!raw) hr = MAPI_E_NOT_ENOUGH_MEMORY;
        if (SUCCEEDED(hr)) {
            copy_bytes(raw, object->data, object->size);
            GlobalUnlock(memory);
            hr = CreateILockBytesOnHGlobal(memory, TRUE, &bytes);
            if (SUCCEEDED(hr)) memory = NULL;
        }
        if (memory) GlobalFree(memory);
        if (SUCCEEDED(hr)) hr = StgOpenStorageOnILockBytes(bytes, NULL, STGM_READ | STGM_SHARE_DENY_WRITE, NULL, 0, &source);
        if (SUCCEEDED(hr)) hr = source->lpVtbl->CopyTo(source, 0, NULL, NULL, (IStorage *)unknown);
        if (SUCCEEDED(hr)) hr = ((IStorage *)unknown)->lpVtbl->Commit((IStorage *)unknown, STGC_DEFAULT);
        if (source) source->lpVtbl->Release(source);
        if (bytes) bytes->lpVtbl->Release(bytes);
    }
    if (unknown) unknown->lpVtbl->Release(unknown);
    if (FAILED(hr)) return tnef_problem(problems, number, attAttachment, PR_ATTACH_DATA_OBJ, hr) ? S_OK : MAPI_E_NOT_ENOUGH_MEMORY;
    return S_OK;
}

/* *modified：ModifyRecipients 已成功（收件者已加入訊息） */
static HRESULT tnef_decode_recipients(LPMESSAGE message, const BYTE *data, ULONG size, TnefProblems *problems, UINT codepage, BOOL *modified)
{
    TnefReader r = {data, size, 0};
    ULONG rows;
    ULONG entry_bytes;
    /* 每列至少 4 位元組（屬性數）；ADRLIST 的大小以 ULONG 計算，溢位時當成損毀 */
    if (!tnef_take32(&r, &rows) || rows > (size - 4) / 4 || !product(rows ? rows : 1, (ULONG)sizeof(ADRENTRY), &entry_bytes) ||
        entry_bytes > UINT32_MAX - (ULONG)offsetof(ADRLIST, aEntries))
        return tnef_problem(problems, 0, attRecipTable, 0, MAPI_E_UNABLE_TO_COMPLETE) ? S_OK : MAPI_E_NOT_ENOUGH_MEMORY;
    LPADRLIST list = NULL;
    HRESULT hr = MAPIAllocateBuffer((ULONG)offsetof(ADRLIST, aEntries) + entry_bytes, (void **)&list);
    if (SUCCEEDED(hr) && !list) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    if (FAILED(hr)) return hr;
    list->cEntries = 0;
    for (ULONG i = 0; hr == S_OK && i < rows; ++i) {
        LPSPropValue values = NULL;
        ULONG count = 0, used = 0;
        hr = tnef_parse_list(data + r.at, size - r.at, (LPMAPIPROP)message, NULL, &values, &count, NULL, &used, problems, 0, attRecipTable, codepage);
        if (hr != S_OK) break; /* S_FALSE：已記問題，之前的列照常加入 */
        r.at += used;
        list->aEntries[list->cEntries++] = (ADRENTRY){0, count, values};
    }
    if (hr == S_FALSE) hr = S_OK;
    if (SUCCEEDED(hr) && list->cEntries) {
        hr = message->lpVtbl->ModifyRecipients(message, MODRECIP_ADD, list);
        if (SUCCEEDED(hr)) *modified = TRUE;
        else hr = tnef_problem(problems, 0, attRecipTable, PR_MESSAGE_RECIPIENTS, hr) ? S_OK : MAPI_E_NOT_ENOUGH_MEMORY;
    }
    for (ULONG i = 0; i < list->cEntries; ++i) MAPIFreeBuffer(list->aEntries[i].rgPropVals);
    MAPIFreeBuffer(list);
    return hr;
}

static HRESULT tnef_finish_attach(LPATTACH *attach, TnefProblems *problems, ULONG number)
{
    if (!*attach) return S_OK;
    HRESULT hr = (*attach)->lpVtbl->SaveChanges(*attach, 0);
    (*attach)->lpVtbl->Release(*attach);
    *attach = NULL;
    if (FAILED(hr)) return tnef_problem(problems, number, attAttachment, 0, hr) ? S_OK : MAPI_E_NOT_ENOUGH_MEMORY;
    return S_OK;
}

/* ASCII 不分大小寫的開頭比對 */
static BOOL tnef_starts_with(const char *text, const char *prefix)
{
    for (; *prefix; ++text, ++prefix) {
        char a = *text, b = *prefix;
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
        if (a != b) return FALSE;
    }
    return TRUE;
}

/* 舊式字串屬性（含 NUL 的 ANSI）：codepage 為 0 時寫成 PT_STRING8，否則依該字碼頁轉成 PT_UNICODE。
   attMessageClass／attOriginalMessageClass 比對舊式類別表時忽略「Microsoft Mail v3.0 」前綴；對應到時改寫成 MAPI 類別，否則保留原文。 */
static HRESULT tnef_legacy_text(LPMAPIPROP target, ULONG tag, const BYTE *data, ULONG size, const TnefSelect *select, TnefProblems *problems,
                                ULONG component, ULONG attribute, UINT codepage)
{
    char *text = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)size + 1);
    if (!text) return MAPI_E_NOT_ENOUGH_MEMORY;
    copy_bytes((BYTE *)text, data, size);
    text[size] = 0;
    if (attribute == attMessageClass || attribute == attOriginalMessageClass) {
        static const char prefix[] = "Microsoft Mail v3.0 ";
        const char *name = tnef_starts_with(text, prefix) ? text + sizeof(prefix) - 1 : text;
        const char *mapped = tnef_class_map(name, 1);
        /* MS-OXTNEF 2.3.3.4：前綴只在比對表格時忽略；表格以外的值保留原文（含前綴） */
        if (mapped != name) {
            char *copy = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)lstrlenA(mapped) + 1);
            if (!copy) {
                HeapFree(GetProcessHeap(), 0, text);
                return MAPI_E_NOT_ENOUGH_MEMORY;
            }
            lstrcpyA(copy, mapped);
            HeapFree(GetProcessHeap(), 0, text);
            text = copy;
        }
    }
    HRESULT hr;
    if (codepage) {
        WCHAR *wide = NULL;
        ULONG chars = 0;
        hr = tnef_wide_text((const BYTE *)text, (ULONG)lstrlenA(text), codepage, &wide, &chars);
        if (SUCCEEDED(hr)) {
            const SPropValue value = {PROP_TAG(PT_UNICODE, PROP_ID(tag)), 0, {.lpszW = wide}};
            hr = tnef_apply_one(target, &value, select, problems, component, attribute);
            HeapFree(GetProcessHeap(), 0, wide);
        } else if (hr == MAPI_E_CORRUPT_DATA) {
            hr = tnef_problem(problems, component, attribute, tag, MAPI_E_CORRUPT_DATA) ? S_OK : MAPI_E_NOT_ENOUGH_MEMORY;
        }
    } else {
        const SPropValue value = {tag, 0, {.lpszA = text}};
        hr = tnef_apply_one(target, &value, select, problems, component, attribute);
    }
    HeapFree(GetProcessHeap(), 0, text);
    return hr;
}

/* attFrom 的寄件者 one-off 項目識別碼（MS-OXCDATA 2.2.5.1）：旗標 0、MAPI_ONE_OFF_UID、版本 0、MAPI_ONE_OFF_UNICODE，
   之後為顯示名稱、位址類型、電子郵件位址三個 UTF-16 字串（各含結尾 NUL）。結果在行程堆積。 */
static HRESULT tnef_one_off(const BYTE *name, ULONG name_size, const BYTE *type, ULONG type_size, const BYTE *address, ULONG address_size,
                            UINT codepage, BYTE **out, ULONG *out_size)
{
    static const BYTE uid[16] = MAPI_ONE_OFF_UID;
    *out = NULL;
    *out_size = 0;
    WCHAR *text[3] = {NULL, NULL, NULL};
    ULONG chars[3] = {0, 0, 0};
    const BYTE *source[3] = {name, type, address};
    const ULONG sizes[3] = {name_size, type_size, address_size};
    HRESULT hr = S_OK;
    ULONG total = 24;
    for (unsigned i = 0; SUCCEEDED(hr) && i < 3; ++i) {
        hr = tnef_wide_text(source[i], sizes[i], codepage, &text[i], &chars[i]);
        ULONG bytes;
        if (SUCCEEDED(hr) && (!product(chars[i] + 1, (ULONG)sizeof(WCHAR), &bytes) || bytes > UINT32_MAX - total)) hr = MAPI_E_NOT_ENOUGH_MEMORY;
        if (SUCCEEDED(hr)) total += bytes;
    }
    BYTE *id = SUCCEEDED(hr) ? HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, total) : NULL;
    if (SUCCEEDED(hr) && !id) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    if (SUCCEEDED(hr)) {
        copy_bytes(id + 4, uid, sizeof(uid)); /* 前 4 位元組旗標為 0；版本（2）為 0 */
        const WORD flags = MAPI_ONE_OFF_UNICODE;
        id[22] = (BYTE)flags;
        id[23] = (BYTE)(flags >> 8);
        ULONG at = 24;
        for (unsigned i = 0; i < 3; ++i) {
            const ULONG bytes = (chars[i] + 1) * (ULONG)sizeof(WCHAR);
            copy_bytes(id + at, (const BYTE *)text[i], bytes);
            at += bytes;
        }
        *out = id;
        *out_size = total;
    }
    for (unsigned i = 0; i < 3; ++i) HeapFree(GetProcessHeap(), 0, text[i]);
    return hr;
}

/* attFrom：TRP（trpid、cbgrtrp、cch、cbRgb）＋顯示名稱（cch 位元組）＋「類型:位址」（cbRgb 位元組）。
   名稱、類型與位址寫成 PR_SENDER_NAME／ADDRTYPE／EMAIL_ADDRESS；trpidOneOff 另建 PR_SENDER_ENTRYID，
   其他 trpid 沒有可還原的項目識別碼，記一筆 PR_SENDER_ENTRYID 的 MAPI_E_NO_SUPPORT 問題。 */
static HRESULT tnef_decode_from(LPMESSAGE message, const BYTE *body, ULONG length, const TnefSelect *select, TnefProblems *problems, UINT codepage)
{
    TRP trp;
    copy_bytes((BYTE *)&trp, body, sizeof(trp));
    if ((ULONG)trp.cch + trp.cbRgb > length - sizeof(TRP))
        return tnef_problem(problems, 0, attFrom, 0, MAPI_E_CORRUPT_DATA) ? S_OK : MAPI_E_NOT_ENOUGH_MEMORY;
    const BYTE *name = body + sizeof(TRP);
    const BYTE *rgb = name + trp.cch;
    HRESULT hr = tnef_legacy_text((LPMAPIPROP)message, PR_SENDER_NAME_A, name, trp.cch, select, problems, 0, attFrom, codepage);
    ULONG colon = 0;
    while (colon < trp.cbRgb && rgb[colon] != ':' && rgb[colon]) ++colon;
    const BOOL typed = colon < trp.cbRgb && rgb[colon] == ':';
    if (SUCCEEDED(hr) && typed) {
        hr = tnef_legacy_text((LPMAPIPROP)message, PR_SENDER_ADDRTYPE_A, rgb, colon, select, problems, 0, attFrom, codepage);
        if (SUCCEEDED(hr))
            hr = tnef_legacy_text((LPMAPIPROP)message, PR_SENDER_EMAIL_ADDRESS_A, rgb + colon + 1, trp.cbRgb - colon - 1, select, problems, 0, attFrom,
                                  codepage);
    }
    if (FAILED(hr) || (select && !tnef_selected(select, PR_SENDER_ENTRYID))) return hr;
    if (trp.trpid != trpidOneOff || !typed)
        return tnef_problem(problems, 0, attFrom, PR_SENDER_ENTRYID, MAPI_E_NO_SUPPORT) ? S_OK : MAPI_E_NOT_ENOUGH_MEMORY;
    BYTE *id = NULL;
    ULONG id_size = 0;
    hr = tnef_one_off(name, trp.cch, rgb, colon, rgb + colon + 1, trp.cbRgb - colon - 1, codepage ? codepage : CP_ACP, &id, &id_size);
    if (hr == MAPI_E_CORRUPT_DATA) return tnef_problem(problems, 0, attFrom, PR_SENDER_ENTRYID, hr) ? S_OK : MAPI_E_NOT_ENOUGH_MEMORY;
    if (FAILED(hr)) return hr;
    const SPropValue value = {PR_SENDER_ENTRYID, 0, {.bin = {id_size, id}}};
    hr = tnef_apply_one((LPMAPIPROP)message, &value, NULL, problems, 0, attFrom);
    HeapFree(GetProcessHeap(), 0, id);
    return hr;
}

/* 讀一個屬性的框架；校驗和另外核對 */
static BOOL tnef_frame(TnefReader *r, BYTE *level, ULONG *att, ULONG *length, const BYTE **body, WORD *checksum)
{
    const BYTE *p, *l;
    if (!tnef_take(r, 1, &l) || !tnef_take32(r, att) || !tnef_take32(r, length) || !tnef_take(r, *length, body) || !tnef_take(r, 2, &p)) return FALSE;
    *level = *l;
    *checksum = tnef_get16(p);
    return TRUE;
}

static BOOL tnef_checksum_ok(const BYTE *body, ULONG length, WORD checksum)
{
    WORD sum = 0;
    for (ULONG i = 0; i < length; ++i) sum = (WORD)(sum + body[i]);
    return sum == checksum;
}

/* 標頭之後的第一個屬性必須是訊息層 attTnefVersion（長度 4、值 0x00010000，MS-OXTNEF 2.1.3.1），否則串流損毀。
   另外預先找出 attOemCodepage：與行程字碼頁不同且為有效字碼頁時傳回該值（字串需轉換），否則傳回 0。 */
static HRESULT tnef_prescan(const BYTE *data, ULONG size, ULONG start, UINT *codepage)
{
    *codepage = 0;
    TnefReader r = {data, size, start};
    BYTE level;
    ULONG att, length;
    const BYTE *body;
    WORD checksum;
    if (!tnef_frame(&r, &level, &att, &length, &body, &checksum) || level != LVL_MESSAGE || att != attTnefVersion || length != 4 ||
        tnef_get32(body) != 0x00010000 || !tnef_checksum_ok(body, length, checksum))
        return MAPI_E_CORRUPT_DATA;
    while (r.at < r.size && tnef_frame(&r, &level, &att, &length, &body, &checksum)) {
        if (level != LVL_MESSAGE || att != attOemCodepage || length < 4 || !tnef_checksum_ok(body, length, checksum)) continue;
        const UINT value = (UINT)tnef_get32(body);
        if (value && value != GetACP() && IsValidCodePage(value)) *codepage = value;
        break;
    }
    return S_OK;
}

static HRESULT tnef_decode_stream(Tnef *t, LPMESSAGE message, const BYTE *data, ULONG size, const TnefSelect *select, TnefProblems *problems, ULONG depth,
                                  ULONG *effects)
{
    TnefReader r = {data, size, 0};
    ULONG signature;
    const BYTE *p;
    if (!tnef_take32(&r, &signature) || signature != TNEF_SIGNATURE || !tnef_take(&r, 2, &p)) return MAPI_E_CORRUPT_DATA;
    UINT codepage = 0;
    HRESULT hr = tnef_prescan(data, size, r.at, &codepage);
    if (FAILED(hr)) return hr;
    const BOOL attachments = tnef_selected(select, PR_MESSAGE_ATTACHMENTS);
    const BOOL recipients = tnef_selected(select, PR_MESSAGE_RECIPIENTS);
    const TnefSelect every = {TNEF_PROP_EXCLUDE, NULL, 0, 0};
    LPATTACH attach = NULL;
    ULONG number = 0;
    while (SUCCEEDED(hr) && r.at < r.size) {
        BYTE level;
        ULONG att, length;
        const BYTE *body;
        WORD checksum;
        if (!tnef_frame(&r, &level, &att, &length, &body, &checksum) || (level != LVL_MESSAGE && level != LVL_ATTACHMENT)) {
            hr = MAPI_E_CORRUPT_DATA;
            break;
        }
        const ULONG component = level == LVL_ATTACHMENT ? number : 0;
        /* MS-OXTNEF 2.3.3.4：舊版寫入端會產生錯誤的訊息類別校驗和，讀取端忽略這兩個屬性的校驗和 */
        const BOOL class_attribute = level == LVL_MESSAGE && (att == attMessageClass || att == attOriginalMessageClass);
        if (!class_attribute && !tnef_checksum_ok(body, length, checksum)) {
            if (!tnef_problem(problems, component, att, 0, MAPI_E_CORRUPT_DATA)) hr = MAPI_E_NOT_ENOUGH_MEMORY;
            continue;
        }
        if (level == LVL_ATTACHMENT) {
            if (!attachments) continue;
            if (att == attAttachRenddata) {
                hr = tnef_finish_attach(&attach, problems, number);
                if (SUCCEEDED(hr)) {
                    hr = message->lpVtbl->CreateAttach(message, NULL, 0, &number, &attach);
                    if (SUCCEEDED(hr) && effects) *effects |= TNEF_EFFECT_ATTACHMENTS;
                }
                if (SUCCEEDED(hr) && length >= sizeof(RENDDATA)) {
                    RENDDATA rend;
                    copy_bytes((BYTE *)&rend, body, sizeof(rend));
                    SPropValue values[2] = {{PR_ATTACH_METHOD, 0, {.l = rend.atyp == atypOle ? ATTACH_OLE : ATTACH_BY_VALUE}},
                                            {PR_RENDERING_POSITION, 0, {.l = (LONG)rend.ulPosition}}};
                    hr = tnef_apply((LPMAPIPROP)attach, values, 2, problems, number, att);
                }
                continue;
            }
            if (!attach) continue; /* attAttachRendData 之前的附件屬性 */
            FILETIME ft;
            if (att == attAttachTitle) { /* 舊式標題是長檔名；8.3 檔名也一併設定 */
                hr = tnef_legacy_text((LPMAPIPROP)attach, PR_ATTACH_LONG_FILENAME_A, body, length, NULL, problems, number, att, codepage);
                if (SUCCEEDED(hr)) hr = tnef_legacy_text((LPMAPIPROP)attach, PR_ATTACH_FILENAME_A, body, length, NULL, problems, number, att, codepage);
            } else if (att == attAttachTransportFilename) {
                hr = tnef_legacy_text((LPMAPIPROP)attach, PR_ATTACH_TRANSPORT_NAME_A, body, length, NULL, problems, number, att, codepage);
            } else if (att == attAttachData || att == attAttachMetaFile) {
                const SPropValue value = {att == attAttachData ? PR_ATTACH_DATA_BIN : PR_ATTACH_RENDERING, 0, {.bin = {length, (LPBYTE)body}}};
                hr = tnef_apply((LPMAPIPROP)attach, (LPSPropValue)&value, 1, problems, number, att);
            } else if ((att == attAttachCreateDate || att == attAttachModifyDate) && length >= 14 && tnef_filetime(body, &ft)) {
                const SPropValue value = {att == attAttachCreateDate ? PR_CREATION_TIME : PR_LAST_MODIFICATION_TIME, 0, {.ft = ft}};
                hr = tnef_apply((LPMAPIPROP)attach, (LPSPropValue)&value, 1, problems, number, att);
            } else if (att == attAttachment) {
                LPSPropValue values = NULL;
                ULONG count = 0;
                TnefObjectValue object;
                hr = tnef_parse_list(body, length, (LPMAPIPROP)attach, &every, &values, &count, &object, NULL, problems, number, att, codepage);
                if (hr == S_OK) {
                    for (ULONG i = 0; i < count; ++i) /* PR_ATTACH_NUM 由目的訊息配發 */
                        if (PROP_ID(values[i].ulPropTag) == PROP_ID(PR_ATTACH_NUM)) values[i].ulPropTag = PROP_TAG(PT_NULL, PROP_ID(PR_ATTACH_NUM));
                    ULONG kept = 0;
                    for (ULONG i = 0; i < count; ++i)
                        if (PROP_TYPE(values[i].ulPropTag) != PT_NULL) values[kept++] = values[i];
                    hr = tnef_apply((LPMAPIPROP)attach, values, kept, problems, number, att);
                    if (SUCCEEDED(hr) && object.kind != TNEF_OBJECT_NONE) hr = tnef_decode_object(t, attach, &object, number, problems, depth);
                }
                if (values) MAPIFreeBuffer(values);
                if (hr == S_FALSE) hr = S_OK;
            }
            continue;
        }
        /* 訊息層 */
        FILETIME ft;
        if (att == attMessageClass)
            hr = tnef_legacy_text((LPMAPIPROP)message, PR_MESSAGE_CLASS_A, body, length, select, problems, 0, att, codepage);
        else if (att == attOriginalMessageClass)
            hr = tnef_legacy_text((LPMAPIPROP)message, PR_ORIG_MESSAGE_CLASS_A, body, length, select, problems, 0, att, codepage);
        else if (att == attSubject) hr = tnef_legacy_text((LPMAPIPROP)message, PR_SUBJECT_A, body, length, select, problems, 0, att, codepage);
        else if (att == attBody) hr = tnef_legacy_text((LPMAPIPROP)message, PR_BODY_A, body, length, select, problems, 0, att, codepage);
        else if ((att == attDateSent || att == attDateRecd || att == attDateModified || att == attDateStart || att == attDateEnd) && length >= 14 &&
                 tnef_filetime(body, &ft)) {
            const ULONG tag = att == attDateSent ? PR_CLIENT_SUBMIT_TIME
                              : att == attDateRecd ? PR_MESSAGE_DELIVERY_TIME
                              : att == attDateStart ? PR_START_DATE
                              : att == attDateEnd ? PR_END_DATE
                                                  : PR_LAST_MODIFICATION_TIME;
            const SPropValue value = {tag, 0, {.ft = ft}};
            hr = tnef_apply_one((LPMAPIPROP)message, &value, select, problems, 0, att);
        } else if (att == attAidOwner && length >= 4) {
            const SPropValue value = {PR_OWNER_APPT_ID, 0, {.l = (LONG)tnef_get32(body)}};
            hr = tnef_apply_one((LPMAPIPROP)message, &value, select, problems, 0, att);
        } else if (att == attRequestRes && length >= 2) {
            const SPropValue value = {PR_RESPONSE_REQUESTED, 0, {.b = tnef_get16(body) ? 1 : 0}};
            hr = tnef_apply_one((LPMAPIPROP)message, &value, select, problems, 0, att);
        } else if (att == attPriority && length >= 2) {
            const WORD priority = tnef_get16(body);
            const SPropValue value = {PR_IMPORTANCE, 0, {.l = priority == prioHigh ? IMPORTANCE_HIGH : priority == prioLow ? IMPORTANCE_LOW : IMPORTANCE_NORMAL}};
            hr = tnef_apply_one((LPMAPIPROP)message, &value, select, problems, 0, att);
        } else if (att == attMessageStatus && length >= 1) {
            const BYTE s = body[0];
            const SPropValue value = {PR_MESSAGE_FLAGS, 0, {.l = (LONG)((s & fmsRead ? MSGFLAG_READ : 0) | (s & fmsHasAttach ? MSGFLAG_HASATTACH : 0) |
                                                                          (s & fmsSubmitted ? MSGFLAG_SUBMIT : 0) | (s & fmsLocal ? MSGFLAG_UNSENT : 0) |
                                                                          (s & fmsModified ? 0 : MSGFLAG_UNMODIFIED))}};
            hr = tnef_apply_one((LPMAPIPROP)message, &value, select, problems, 0, att);
        } else if (att == attFrom && length >= sizeof(TRP)) {
            hr = tnef_decode_from(message, body, length, select, problems, codepage);
        } else if (att == attRecipTable) {
            BOOL modified = FALSE;
            if (recipients) hr = tnef_decode_recipients(message, body, length, problems, codepage, &modified);
            if (modified && effects) *effects |= TNEF_EFFECT_RECIPIENTS;
        } else if (att == attMAPIProps) {
            LPSPropValue values = NULL;
            ULONG count = 0;
            hr = tnef_parse_list(body, length, (LPMAPIPROP)message, select, &values, &count, NULL, NULL, problems, 0, att, codepage);
            if (hr == S_OK) hr = tnef_apply((LPMAPIPROP)message, values, count, problems, 0, att);
            if (values) MAPIFreeBuffer(values);
            if (hr == S_FALSE) hr = S_OK;
        }
        /* 其他屬性（attTnefVersion、attOemCodepage、attMessageID、attOwner、attSentFor 與未知屬性）不寫入訊息 */
    }
    const HRESULT finished = tnef_finish_attach(&attach, problems, number);
    return FAILED(hr) ? hr : finished;
}

static HRESULT tnef_load_input(Tnef *t)
{
    if (t->input_loaded) return S_OK;
    const HRESULT hr = rtf_sync_drain(t->stream, &t->input);
    if (SUCCEEDED(hr)) t->input_loaded = TRUE;
    return hr;
}

/* 呼叫時須持鎖：依選擇解碼到訊息；收件者與附件只建立一次（解碼失敗但已建立者也算） */
static HRESULT tnef_extract(Tnef *t, TnefSelect *select, TnefProblems *problems)
{
    HRESULT hr = tnef_load_input(t);
    if (SUCCEEDED(hr) && t->decoded_recipients) hr = tnef_unselect(select, PROP_ID(PR_MESSAGE_RECIPIENTS));
    if (SUCCEEDED(hr) && t->decoded_attachments) hr = tnef_unselect(select, PROP_ID(PR_MESSAGE_ATTACHMENTS));
    ULONG effects = 0;
    if (SUCCEEDED(hr)) hr = tnef_decode_stream(t, t->message, t->input.bytes, t->input.size, select, problems, 0, &effects);
    if (effects & TNEF_EFFECT_RECIPIENTS) t->decoded_recipients = TRUE;
    if (effects & TNEF_EFFECT_ATTACHMENTS) t->decoded_attachments = TRUE;
    if (SUCCEEDED(hr)) {
        t->extracted = TRUE;
        if (tnef_selected(select, PR_MESSAGE_RECIPIENTS)) t->decoded_recipients = TRUE;
        if (tnef_selected(select, PR_MESSAGE_ATTACHMENTS)) t->decoded_attachments = TRUE;
    }
    return hr;
}

/* ---------- ITnef ---------- */

static void tnef_plan_free(TnefPlan *plan)
{
    HeapFree(GetProcessHeap(), 0, plan->message.ids);
    HeapFree(GetProcessHeap(), 0, plan->attachments.ids);
    for (ULONG i = 0; i < plan->contained_count; ++i) HeapFree(GetProcessHeap(), 0, plan->contained[i].select.ids);
    HeapFree(GetProcessHeap(), 0, plan->contained);
    for (ULONG i = 0; i < plan->override_count; ++i) MAPIFreeBuffer(plan->overrides[i].values);
    HeapFree(GetProcessHeap(), 0, plan->overrides);
    if (plan->recipient_table) plan->recipient_table->lpVtbl->Release(plan->recipient_table);
    *plan = (TnefPlan){0};
}

static HRESULT WINAPI tnef_query(ITnef *iface, REFIID iid, void **out)
{
    if (!out) return MAPI_E_INVALID_PARAMETER;
    *out = NULL;
    if (!iid) return MAPI_E_INVALID_PARAMETER;
    if (!storage_iid(iid, 0) && !storage_iid(iid, 0x00020319)) return MAPI_E_INTERFACE_NOT_SUPPORTED;
    InterlockedIncrement(&tnef_of(iface)->references);
    *out = iface;
    return S_OK;
}

static ULONG WINAPI tnef_addref(ITnef *iface) { return (ULONG)InterlockedIncrement(&tnef_of(iface)->references); }

static ULONG WINAPI tnef_release(ITnef *iface)
{
    Tnef *t = tnef_of(iface);
    const LONG left = InterlockedDecrement(&t->references);
    if (left) return (ULONG)left;
    tnef_plan_free(&t->plan);
    CoTaskMemFree(t->input.bytes);
    if (t->message) t->message->lpVtbl->Release(t->message);
    if (t->stream) t->stream->lpVtbl->Release(t->stream);
    if (t->support) t->support->lpVtbl->Release(t->support);
    if (t->book) t->book->lpVtbl->Release(t->book);
    DeleteCriticalSection(&t->lock);
    HeapFree(GetProcessHeap(), 0, t);
    return 0;
}

static BOOL tnef_encoding(const Tnef *t) { return (t->flags & TNEF_ENCODE) != 0; }

static HRESULT WINAPI tnef_add_props(ITnef *iface, ULONG flags, ULONG element, LPVOID data, LPSPropTagArray tags)
{
    Tnef *t = tnef_of(iface);
    const ULONG known = TNEF_PROP_INCLUDE | TNEF_PROP_EXCLUDE | TNEF_PROP_CONTAINED | TNEF_PROP_MESSAGE_ONLY | TNEF_PROP_ATTACHMENTS_ONLY |
                        TNEF_PROP_CONTAINED_TNEF;
    if (flags & ~known) return MAPI_E_UNKNOWN_FLAGS;
    const ULONG mode = flags & (TNEF_PROP_INCLUDE | TNEF_PROP_EXCLUDE);
    const BOOL contained = (flags & (TNEF_PROP_CONTAINED | TNEF_PROP_CONTAINED_TNEF)) != 0;
    if (!mode || mode == (TNEF_PROP_INCLUDE | TNEF_PROP_EXCLUDE)) return MAPI_E_INVALID_PARAMETER;
    if ((flags & TNEF_PROP_MESSAGE_ONLY) && (flags & TNEF_PROP_ATTACHMENTS_ONLY)) return MAPI_E_INVALID_PARAMETER;
    if (tags && prop_bad_tags(tags)) return MAPI_E_INVALID_PARAMETER;
    if (mode == TNEF_PROP_INCLUDE && !tags) return MAPI_E_INVALID_PARAMETER;
    (void)data; /* 只輸出到 TNEF 串流，不另外寫檔 */
    EnterCriticalSection(&t->lock);
    HRESULT hr = !tnef_encoding(t) ? MAPI_E_NO_SUPPORT : t->finished ? MAPI_E_CALL_FAILED : S_OK;
    if (SUCCEEDED(hr) && contained && !element) { /* 元素 0 為訊息本身 */
        hr = tnef_select_merge(&t->plan.message, mode, tags);
    } else if (SUCCEEDED(hr) && contained) {
        TnefContained *c = NULL;
        for (ULONG i = 0; i < t->plan.contained_count && !c; ++i)
            if (t->plan.contained[i].element == element) c = &t->plan.contained[i];
        if (!c) {
            if (!prop_grow((void **)&t->plan.contained, &t->plan.contained_capacity, t->plan.contained_count + 1, sizeof(*c))) hr = MAPI_E_NOT_ENOUGH_MEMORY;
            else {
                c = &t->plan.contained[t->plan.contained_count++];
                *c = (TnefContained){element, {0, NULL, 0, 0}};
            }
        }
        if (c) hr = tnef_select_merge(&c->select, mode, tags);
    } else if (SUCCEEDED(hr)) { /* 兩個旗標都沒有時同時套用到訊息與附件 */
        if (!(flags & TNEF_PROP_ATTACHMENTS_ONLY)) hr = tnef_select_merge(&t->plan.message, mode, tags);
        if (SUCCEEDED(hr) && !(flags & TNEF_PROP_MESSAGE_ONLY)) hr = tnef_select_merge(&t->plan.attachments, mode, tags);
        if (SUCCEEDED(hr) && (flags & TNEF_PROP_ATTACHMENTS_ONLY)) t->plan.attachments_explicit = TRUE;
    }
    LeaveCriticalSection(&t->lock);
    return hr;
}

static HRESULT WINAPI tnef_set_props(ITnef *iface, ULONG flags, ULONG element, ULONG count, LPSPropValue props)
{
    Tnef *t = tnef_of(iface);
    if (flags & ~TNEF_PROP_CONTAINED) return MAPI_E_UNKNOWN_FLAGS;
    if (!count || !props || tnef_bad_values(props, count)) return MAPI_E_INVALID_PARAMETER;
    const BOOL message = !(flags & TNEF_PROP_CONTAINED); /* 沒有 CONTAINED 時套用到訊息；有時 ulElemID 為附件編號（可為 0） */
    if (message) element = 0;
    LPSPropValue copy = NULL;
    HRESULT hr = tnef_copy_values(count, props, &copy);
    if (FAILED(hr)) return hr;
    EnterCriticalSection(&t->lock);
    hr = !tnef_encoding(t) ? MAPI_E_NO_SUPPORT : t->finished ? MAPI_E_CALL_FAILED : S_OK;
    if (SUCCEEDED(hr) && !prop_grow((void **)&t->plan.overrides, &t->plan.override_capacity, t->plan.override_count + 1, sizeof(TnefOverride)))
        hr = MAPI_E_NOT_ENOUGH_MEMORY;
    if (SUCCEEDED(hr)) {
        t->plan.overrides[t->plan.override_count++] = (TnefOverride){element, copy, count, message};
        copy = NULL;
    }
    LeaveCriticalSection(&t->lock);
    if (copy) MAPIFreeBuffer(copy);
    return hr;
}

static HRESULT WINAPI tnef_encode_recips(ITnef *iface, ULONG flags, LPMAPITABLE table)
{
    Tnef *t = tnef_of(iface);
    if (flags) return MAPI_E_UNKNOWN_FLAGS;
    if (table && IsBadReadPtr(table, sizeof(void *))) return MAPI_E_INVALID_PARAMETER;
    EnterCriticalSection(&t->lock);
    HRESULT hr = !tnef_encoding(t) ? MAPI_E_NO_SUPPORT : t->finished ? MAPI_E_CALL_FAILED : S_OK;
    if (SUCCEEDED(hr)) {
        if (table) table->lpVtbl->AddRef(table);
        if (t->plan.recipient_table) t->plan.recipient_table->lpVtbl->Release(t->plan.recipient_table);
        t->plan.recipient_table = table;
        t->plan.recipients = TRUE;
    }
    LeaveCriticalSection(&t->lock);
    return hr;
}

static HRESULT WINAPI tnef_extract_props(ITnef *iface, ULONG flags, LPSPropTagArray tags, LPSTnefProblemArray *problems)
{
    Tnef *t = tnef_of(iface);
    if (problems) {
        if (IsBadWritePtr(problems, sizeof(*problems))) return MAPI_E_INVALID_PARAMETER;
        *problems = NULL;
    }
    if (flags & ~(TNEF_PROP_INCLUDE | TNEF_PROP_EXCLUDE)) return MAPI_E_UNKNOWN_FLAGS;
    const ULONG mode = flags & (TNEF_PROP_INCLUDE | TNEF_PROP_EXCLUDE);
    if (mode == (TNEF_PROP_INCLUDE | TNEF_PROP_EXCLUDE) || (tags && prop_bad_tags(tags)) || (mode == TNEF_PROP_INCLUDE && !tags))
        return MAPI_E_INVALID_PARAMETER;
    TnefSelect select = {0, NULL, 0, 0};
    HRESULT hr = tnef_select_merge(&select, mode ? mode : TNEF_PROP_EXCLUDE, mode ? tags : NULL); /* 沒有旗標時擷取全部 */
    TnefProblems list = {NULL, 0, 0};
    EnterCriticalSection(&t->lock);
    if (SUCCEEDED(hr) && tnef_encoding(t)) hr = MAPI_E_NO_SUPPORT;
    if (SUCCEEDED(hr)) hr = tnef_extract(t, &select, &list);
    LeaveCriticalSection(&t->lock);
    HeapFree(GetProcessHeap(), 0, select.ids);
    return tnef_problems_out(&list, SUCCEEDED(hr) ? S_OK : hr, problems);
}

static HRESULT WINAPI tnef_finish(ITnef *iface, ULONG flags, WORD *key, LPSTnefProblemArray *problems)
{
    Tnef *t = tnef_of(iface);
    if (problems) {
        if (IsBadWritePtr(problems, sizeof(*problems))) return MAPI_E_INVALID_PARAMETER;
        *problems = NULL;
    }
    if (flags) return MAPI_E_UNKNOWN_FLAGS;
    if (key && IsBadWritePtr(key, sizeof(*key))) return MAPI_E_INVALID_PARAMETER;
    TnefProblems list = {NULL, 0, 0};
    EnterCriticalSection(&t->lock);
    HRESULT hr = S_OK;
    if (!tnef_encoding(t)) {
        if (!t->extracted) {
            TnefSelect every = {TNEF_PROP_EXCLUDE, NULL, 0, 0};
            hr = tnef_extract(t, &every, &list);
            HeapFree(GetProcessHeap(), 0, every.ids);
        }
    } else if (!t->finished && !t->header_written) { /* 元件編碼已逐一寫出時不再寫整份 */
        RtfBuffer out = {0};
        hr = tnef_encode_message(t, t->message, &t->plan, &out, &list, 0);
        if (SUCCEEDED(hr)) hr = tnef_flush(t, &out);
        CoTaskMemFree(out.bytes);
    }
    if (SUCCEEDED(hr)) t->finished = TRUE;
    if (SUCCEEDED(hr) && key) *key = t->key;
    LeaveCriticalSection(&t->lock);
    return tnef_problems_out(&list, hr, problems);
}

static HRESULT WINAPI tnef_finish_component(ITnef *iface, ULONG flags, ULONG component, LPSPropTagArray custom_tags, LPSPropValue custom,
                                            LPSPropTagArray tags, LPSTnefProblemArray *problems)
{
    Tnef *t = tnef_of(iface);
    if (problems) {
        if (IsBadWritePtr(problems, sizeof(*problems))) return MAPI_E_INVALID_PARAMETER;
        *problems = NULL;
    }
    const ULONG kind = flags & (TNEF_COMPONENT_MESSAGE | TNEF_COMPONENT_ATTACHMENT);
    if (flags & ~kind) return MAPI_E_UNKNOWN_FLAGS;
    if (kind != TNEF_COMPONENT_MESSAGE && kind != TNEF_COMPONENT_ATTACHMENT) return MAPI_E_INVALID_PARAMETER;
    if (kind == TNEF_COMPONENT_MESSAGE && component) return MAPI_E_INVALID_PARAMETER;
    if ((tags && prop_bad_tags(tags)) || (custom_tags && prop_bad_tags(custom_tags)) || (!custom_tags != !custom)) return MAPI_E_INVALID_PARAMETER;
    if (custom_tags && tnef_bad_values(custom, custom_tags->cValues)) return MAPI_E_INVALID_PARAMETER;
    TnefProblems list = {NULL, 0, 0};
    EnterCriticalSection(&t->lock);
    HRESULT hr = !tnef_encoding(t) || !(t->flags & TNEF_COMPONENT_ENCODING) ? MAPI_E_NO_SUPPORT : t->finished ? MAPI_E_CALL_FAILED : S_OK;
    TnefPlan plan = {0};
    TnefSelect select = {0, NULL, 0, 0};
    if (SUCCEEDED(hr)) { /* 從 AddProps 累積的選擇開始，lpPropList 以 INCLUDE 併入；兩者都沒有時為全部屬性 */
        const TnefSelect *base = &t->plan.message;
        if (kind == TNEF_COMPONENT_ATTACHMENT) {
            base = tnef_contained_select(&t->plan, component);
            if (!base) base = &t->plan.attachments;
        }
        hr = tnef_select_copy(&select, base);
        if (SUCCEEDED(hr) && tags) hr = tnef_select_merge(&select, TNEF_PROP_INCLUDE, tags);
        if (SUCCEEDED(hr) && !select.mode) select.mode = TNEF_PROP_EXCLUDE;
    }
    /* 自訂值：與 SetProps 相同，只對這個元件；暫時放進覆寫清單，完成後移除 */
    const ULONG saved = t->plan.override_count;
    if (SUCCEEDED(hr) && custom_tags && custom_tags->cValues) {
        LPSPropValue copy = NULL;
        hr = tnef_copy_values(custom_tags->cValues, custom, &copy);
        if (SUCCEEDED(hr)) /* 標籤以 lpCustomPropList 為準 */
            for (ULONG i = 0; i < custom_tags->cValues; ++i)
                if (PROP_TYPE(custom_tags->aulPropTag[i]) == PROP_TYPE(copy[i].ulPropTag)) copy[i].ulPropTag = custom_tags->aulPropTag[i];
        if (SUCCEEDED(hr) && !prop_grow((void **)&t->plan.overrides, &t->plan.override_capacity, saved + 1, sizeof(TnefOverride)))
            hr = MAPI_E_NOT_ENOUGH_MEMORY;
        if (SUCCEEDED(hr)) {
            t->plan.overrides[t->plan.override_count++] =
                (TnefOverride){kind == TNEF_COMPONENT_MESSAGE ? 0 : component, copy, custom_tags->cValues, kind == TNEF_COMPONENT_MESSAGE};
            copy = NULL;
        }
        if (copy) MAPIFreeBuffer(copy);
    }
    RtfBuffer out = {0};
    if (SUCCEEDED(hr) && !t->header_written) tnef_header(t, &out, &hr);
    if (SUCCEEDED(hr) && kind == TNEF_COMPONENT_MESSAGE) {
        plan.recipients = t->plan.recipients || tnef_selected(&select, PR_MESSAGE_RECIPIENTS);
        plan.recipient_table = t->plan.recipient_table;
        plan.overrides = t->plan.overrides;
        plan.override_count = t->plan.override_count;
        hr = tnef_encode_message_level(t, t->message, &plan, &select, &out, &list);
    } else if (SUCCEEDED(hr)) {
        hr = tnef_encode_attachment(t, &t->plan, t->message, component, &select, &out, &list, 0);
    }
    if (SUCCEEDED(hr)) hr = tnef_flush(t, &out);
    if (SUCCEEDED(hr)) t->header_written = TRUE;
    CoTaskMemFree(out.bytes);
    while (t->plan.override_count > saved) MAPIFreeBuffer(t->plan.overrides[--t->plan.override_count].values);
    LeaveCriticalSection(&t->lock);
    HeapFree(GetProcessHeap(), 0, select.ids);
    return tnef_problems_out(&list, hr, problems);
}

/* ---------- OpenTaggedBody ---------- */

typedef struct TaggedBody {
    IStream iface;
    LONG references;
    IStream *buffer; /* 記憶體串流 */
    LPMESSAGE message;
    Tnef *owner;
    BOOL writable;
} TaggedBody;

static TaggedBody *tagged_of(IStream *iface) { return (TaggedBody *)iface; }

static HRESULT WINAPI tagged_query(IStream *iface, REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!iid) return E_POINTER;
    static const GUID sequential = {0x0c733a30, 0x2a1c, 0x11ce, {0xad, 0xe5, 0, 0xaa, 0, 0x44, 0x77, 0x3d}}; /* IID_ISequentialStream */
    if (!storage_iid(iid, 0) && !storage_iid(iid, 0x0c) && !InlineIsEqualGUID(iid, &sequential)) return E_NOINTERFACE;
    InterlockedIncrement(&tagged_of(iface)->references);
    *out = iface;
    return S_OK;
}

static ULONG WINAPI tagged_addref(IStream *iface) { return (ULONG)InterlockedIncrement(&tagged_of(iface)->references); }

static ULONG WINAPI tagged_release(IStream *iface)
{
    TaggedBody *b = tagged_of(iface);
    const LONG left = InterlockedDecrement(&b->references);
    if (left) return (ULONG)left;
    b->buffer->lpVtbl->Release(b->buffer);
    b->message->lpVtbl->Release(b->message);
    b->owner->iface.lpVtbl->Release(&b->owner->iface);
    HeapFree(GetProcessHeap(), 0, b);
    return 0;
}

#define TAGGED_FORWARD(name, params, args)                                                                                         \
    static HRESULT WINAPI tagged_##name params { return tagged_of(iface)->buffer->lpVtbl->name args; }
TAGGED_FORWARD(Read, (IStream *iface, void *data, ULONG size, ULONG *read), (tagged_of(iface)->buffer, data, size, read))
TAGGED_FORWARD(Seek, (IStream *iface, LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER *at), (tagged_of(iface)->buffer, move, origin, at))
TAGGED_FORWARD(Stat, (IStream *iface, STATSTG *stat, DWORD flags), (tagged_of(iface)->buffer, stat, flags))
TAGGED_FORWARD(CopyTo, (IStream *iface, IStream *to, ULARGE_INTEGER size, ULARGE_INTEGER *read, ULARGE_INTEGER *written),
               (tagged_of(iface)->buffer, to, size, read, written))
TAGGED_FORWARD(LockRegion, (IStream *iface, ULARGE_INTEGER at, ULARGE_INTEGER size, DWORD kind), (tagged_of(iface)->buffer, at, size, kind))
TAGGED_FORWARD(UnlockRegion, (IStream *iface, ULARGE_INTEGER at, ULARGE_INTEGER size, DWORD kind), (tagged_of(iface)->buffer, at, size, kind))
#undef TAGGED_FORWARD

static HRESULT WINAPI tagged_write(IStream *iface, const void *data, ULONG size, ULONG *written)
{
    TaggedBody *b = tagged_of(iface);
    if (!b->writable) return STG_E_ACCESSDENIED;
    return b->buffer->lpVtbl->Write(b->buffer, data, size, written);
}

static HRESULT WINAPI tagged_set_size(IStream *iface, ULARGE_INTEGER size)
{
    TaggedBody *b = tagged_of(iface);
    if (!b->writable) return STG_E_ACCESSDENIED;
    return b->buffer->lpVtbl->SetSize(b->buffer, size);
}

static HRESULT WINAPI tagged_revert(IStream *iface)
{
    (void)iface;
    return S_OK;
}

static HRESULT WINAPI tagged_clone(IStream *iface, IStream **out)
{
    (void)iface;
    if (out) *out = NULL;
    return STG_E_INVALIDFUNCTION;
}

/* 一個標籤「[[名稱 : 序號 in 容器]]」：成功時傳回結尾位置與序號 */
static BOOL tagged_parse(const char *text, ULONG size, ULONG at, ULONG *end, ULONG *index)
{
    if (size - at < 4 || text[at] != '[' || text[at + 1] != '[') return FALSE;
    ULONG close = at + 2;
    while (close + 1 < size && !(text[close] == ']' && text[close + 1] == ']') && text[close] != '\r' && text[close] != '\n') ++close;
    if (close + 1 >= size || text[close] != ']') return FALSE;
    ULONG colon = close;
    while (colon > at + 2 && text[colon] != ':') --colon;
    if (text[colon] != ':') return FALSE;
    ULONG p = colon + 1, value = 0;
    BOOL digits = FALSE;
    while (p < close && text[p] == ' ') ++p;
    while (p < close && text[p] >= '0' && text[p] <= '9') {
        if (value < 100000000) value = value * 10 + (ULONG)(text[p] - '0');
        digits = TRUE;
        ++p;
    }
    while (p < close && text[p] == ' ') ++p;
    if (!digits || close - p < 2 || text[p] != 'i' || text[p + 1] != 'n') return FALSE;
    *end = close + 2;
    *index = value;
    return TRUE;
}

/* Commit：移除標籤、更新附件位置、寫回 PR_BODY_A */
static HRESULT WINAPI tagged_commit(IStream *iface, DWORD flags)
{
    TaggedBody *b = tagged_of(iface);
    (void)flags;
    if (!b->writable) return S_OK;
    STATSTG stat;
    HRESULT hr = b->buffer->lpVtbl->Stat(b->buffer, &stat, STATFLAG_NONAME);
    if (SUCCEEDED(hr) && stat.cbSize.QuadPart > TNEF_DATA_LIMIT) hr = MAPI_E_TOO_BIG;
    const ULONG size = SUCCEEDED(hr) ? (ULONG)stat.cbSize.QuadPart : 0;
    char *text = SUCCEEDED(hr) ? HeapAlloc(GetProcessHeap(), 0, (SIZE_T)size + 1) : NULL;
    if (SUCCEEDED(hr) && !text) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    if (SUCCEEDED(hr)) {
        ULONG got = 0;
        const LARGE_INTEGER start = {.QuadPart = 0};
        ULARGE_INTEGER position;
        const LARGE_INTEGER zero = {.QuadPart = 0};
        hr = b->buffer->lpVtbl->Seek(b->buffer, zero, STREAM_SEEK_CUR, &position);
        if (SUCCEEDED(hr)) hr = b->buffer->lpVtbl->Seek(b->buffer, start, STREAM_SEEK_SET, NULL);
        if (SUCCEEDED(hr)) hr = b->buffer->lpVtbl->Read(b->buffer, text, size, &got);
        if (SUCCEEDED(hr) && got != size) hr = STG_E_READFAULT;
        if (SUCCEEDED(hr)) {
            const LARGE_INTEGER back = {.QuadPart = (LONGLONG)position.QuadPart};
            hr = b->buffer->lpVtbl->Seek(b->buffer, back, STREAM_SEEK_SET, NULL);
        }
    }
    ULONG *numbers = NULL, count = 0;
    if (SUCCEEDED(hr)) hr = tnef_attachment_numbers(b->message, &numbers, &count);
    ULONG out = 0;
    for (ULONG at = 0; SUCCEEDED(hr) && at < size;) {
        ULONG end, index;
        if (tagged_parse(text, size, at, &end, &index)) {
            const ULONG slot = index - b->owner->key;
            if (index >= b->owner->key && slot < count) {
                LPATTACH attach = NULL;
                if (SUCCEEDED(b->message->lpVtbl->OpenAttach(b->message, numbers[slot], NULL, MAPI_MODIFY, &attach))) {
                    SPropValue position = {PR_RENDERING_POSITION, 0, {.l = (LONG)out}};
                    LPSPropProblemArray failures = NULL;
                    if (SUCCEEDED(attach->lpVtbl->SetProps(attach, 1, &position, &failures))) attach->lpVtbl->SaveChanges(attach, 0);
                    if (failures) MAPIFreeBuffer(failures);
                    attach->lpVtbl->Release(attach);
                }
                at = end;
                continue;
            }
        }
        text[out++] = text[at++];
    }
    HeapFree(GetProcessHeap(), 0, numbers);
    if (SUCCEEDED(hr)) hr = rtf_sync_write(b->message, PR_BODY_A, (const BYTE *)text, out); /* IStream，不支援時 SetProps */
    HeapFree(GetProcessHeap(), 0, text);
    return hr;
}

static IStreamVtbl tagged_vtable = {
    tagged_query, tagged_addref, tagged_release, tagged_Read, tagged_write, tagged_Seek, tagged_set_size, tagged_CopyTo,
    tagged_commit, tagged_revert, tagged_LockRegion, tagged_UnlockRegion, tagged_Stat, tagged_clone,
};

typedef struct TaggedSpot {
    ULONG at, index; /* 插入位置（位元組）、附件在附件表中的順序 */
    char name[MAX_PATH];
} TaggedSpot;

static char *tagged_text(char *at, const char *text)
{
    while (*text) *at++ = *text++;
    return at;
}

static char *tagged_decimal(char *at, ULONG value)
{
    char digits[10];
    int n = 0;
    do {
        digits[n++] = (char)('0' + value % 10);
        value /= 10;
    } while (value);
    while (n) *at++ = digits[--n];
    return at;
}

/* 讀取用的標籤本文：依 PR_RENDERING_POSITION（-1 為不顯示）在 ANSI 本文插入「[[名稱 : 序號 in 串流名稱]]」，
   位置超過本文長度時放在結尾；名稱依序取 PR_ATTACH_LONG_FILENAME、PR_ATTACH_FILENAME、PR_DISPLAY_NAME */
static HRESULT tagged_build(Tnef *t, LPMESSAGE message, IStream *buffer)
{
    RtfBuffer body = {0};
    HRESULT hr = rtf_sync_read(message, PR_BODY_A, &body);
    if (hr == MAPI_E_NOT_FOUND) hr = S_OK;
    while (SUCCEEDED(hr) && body.size && !body.bytes[body.size - 1]) --body.size;
    ULONG *numbers = NULL, count = 0, used = 0;
    if (SUCCEEDED(hr)) hr = tnef_attachment_numbers(message, &numbers, &count);
    TaggedSpot *spots = NULL;
    if (SUCCEEDED(hr) && count) {
        spots = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (SIZE_T)count * sizeof(*spots));
        if (!spots) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    }
    for (ULONG i = 0; SUCCEEDED(hr) && i < count; ++i) {
        LPATTACH attach = NULL;
        if (FAILED(message->lpVtbl->OpenAttach(message, numbers[i], NULL, 0, &attach)) || !attach) continue;
        SizedSPropTagArray(4, tags) = {4, {PR_RENDERING_POSITION, PR_ATTACH_LONG_FILENAME_A, PR_ATTACH_FILENAME_A, PR_DISPLAY_NAME_A}};
        ULONG n = 0;
        LPSPropValue values = NULL;
        if (SUCCEEDED(attach->lpVtbl->GetProps(attach, (LPSPropTagArray)(void *)&tags, 0, &n, &values)) && values && n == 4 &&
            values[0].ulPropTag == PR_RENDERING_POSITION && values[0].Value.l != -1) {
            TaggedSpot *spot = &spots[used++];
            spot->at = (ULONG)values[0].Value.l < body.size ? (ULONG)values[0].Value.l : body.size;
            spot->index = i;
            const char *name = "";
            for (ULONG k = 1; k < 4 && !name[0]; ++k)
                if (values[k].ulPropTag == tags.aulPropTag[k] && values[k].Value.lpszA) name = values[k].Value.lpszA;
            lstrcpynA(spot->name, name, MAX_PATH);
        }
        if (values) MAPIFreeBuffer(values);
        attach->lpVtbl->Release(attach);
    }
    for (ULONG i = 1; i < used; ++i) { /* 依位置排序，同位置保持附件順序 */
        const TaggedSpot spot = spots[i];
        ULONG k = i;
        while (k && spots[k - 1].at > spot.at) {
            spots[k] = spots[k - 1];
            --k;
        }
        spots[k] = spot;
    }
    RtfBuffer text = {0};
    ULONG from = 0;
    for (ULONG k = 0; SUCCEEDED(hr) && k <= used; ++k) {
        const ULONG to = k < used ? spots[k].at : body.size;
        if (to > from) hr = rtf_append(&text, body.bytes + from, to - from);
        from = to > from ? to : from;
        if (SUCCEEDED(hr) && k < used) {
            char tag[MAX_PATH * 2 + 32];
            char *at = tagged_text(tag, "[[");
            at = tagged_text(at, spots[k].name);
            at = tagged_text(at, " : ");
            at = tagged_decimal(at, (ULONG)t->key + spots[k].index);
            at = tagged_text(at, " in ");
            at = tagged_text(at, t->name);
            at = tagged_text(at, "]]");
            hr = rtf_append(&text, (const BYTE *)tag, (ULONG)(at - tag));
        }
    }
    if (SUCCEEDED(hr)) hr = rtf_write_all(buffer, text.bytes, text.size);
    if (SUCCEEDED(hr)) {
        const LARGE_INTEGER start = {.QuadPart = 0};
        hr = buffer->lpVtbl->Seek(buffer, start, STREAM_SEEK_SET, NULL);
    }
    CoTaskMemFree(text.bytes);
    CoTaskMemFree(body.bytes);
    HeapFree(GetProcessHeap(), 0, numbers);
    HeapFree(GetProcessHeap(), 0, spots);
    return hr;
}

static HRESULT WINAPI tnef_open_tagged_body(ITnef *iface, LPMESSAGE message, ULONG flags, LPSTREAM *out)
{
    Tnef *t = tnef_of(iface);
    if (!out || IsBadWritePtr(out, sizeof(*out))) return MAPI_E_INVALID_PARAMETER;
    *out = NULL;
    if (flags & ~(MAPI_CREATE | MAPI_MODIFY)) return MAPI_E_UNKNOWN_FLAGS;
    if ((flags & MAPI_CREATE) && !(flags & MAPI_MODIFY)) return MAPI_E_INVALID_PARAMETER;
    if (!message || IsBadReadPtr(message, sizeof(void *))) return MAPI_E_INVALID_PARAMETER;
    TaggedBody *b = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*b));
    if (!b) return MAPI_E_NOT_ENOUGH_MEMORY;
    HRESULT hr = CreateStreamOnHGlobal(NULL, TRUE, &b->buffer);
    if (SUCCEEDED(hr) && !(flags & MAPI_CREATE)) {
        EnterCriticalSection(&t->lock);
        hr = tagged_build(t, message, b->buffer);
        LeaveCriticalSection(&t->lock);
    }
    if (FAILED(hr)) {
        if (b->buffer) b->buffer->lpVtbl->Release(b->buffer);
        HeapFree(GetProcessHeap(), 0, b);
        return hr;
    }
    b->iface.lpVtbl = &tagged_vtable;
    b->references = 1;
    message->lpVtbl->AddRef(message);
    b->message = message;
    t->iface.lpVtbl->AddRef(&t->iface);
    b->owner = t;
    b->writable = (flags & MAPI_MODIFY) != 0;
    *out = &b->iface;
    return S_OK;
}

static ITnefVtbl tnef_vtable = {
    tnef_query, tnef_addref, tnef_release, tnef_add_props, tnef_extract_props, tnef_finish, tnef_open_tagged_body,
    tnef_set_props, tnef_encode_recips, tnef_finish_component,
};

/* ---------- 匯出 ---------- */

static HRESULT tnef_open(LPVOID support, LPSTREAM stream, LPSTR name, ULONG flags, LPMESSAGE message, WORD key, LPADRBOOK book, BOOL extended,
                         LPITNEF *out)
{
    if (!out || IsBadWritePtr(out, sizeof(*out))) return MAPI_E_INVALID_PARAMETER;
    *out = NULL;
    const ULONG known = TNEF_ENCODE | TNEF_PURE | TNEF_COMPATIBILITY | TNEF_BEST_DATA | TNEF_COMPONENT_ENCODING;
    if (flags & ~known) return MAPI_E_UNKNOWN_FLAGS;
    if (!stream || IsBadReadPtr(stream, sizeof(void *)) || !message || IsBadReadPtr(message, sizeof(void *))) return MAPI_E_INVALID_PARAMETER;
    if (extended && !support && !book) return MAPI_E_INVALID_PARAMETER; /* TNEF_PURE 與其他模式並用時以 TNEF_PURE 為準 */
    ULONG length = 0;
    if (name) {
        if (IsBadStringPtrA(name, MAX_PATH + 1)) return MAPI_E_INVALID_PARAMETER;
        length = (ULONG)lstrlenA(name);
        if (length > MAX_PATH) return MAPI_E_INVALID_PARAMETER;
        for (ULONG i = 0; i < length; ++i)
            if (name[i] == '[' || name[i] == ']' || name[i] == ':') return MAPI_E_INVALID_PARAMETER;
    }
    if ((flags & TNEF_ENCODE) && !length) return MAPI_E_INVALID_PARAMETER;
    Tnef *t = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*t));
    if (!t) return MAPI_E_NOT_ENOUGH_MEMORY;
    t->iface.lpVtbl = &tnef_vtable;
    t->references = 1;
    InitializeCriticalSection(&t->lock);
    t->flags = flags;
    t->key = key;
    if (length) copy_bytes((BYTE *)t->name, (const BYTE *)name, length);
    t->name[length] = 0;
    if (support) {
        ((IUnknown *)support)->lpVtbl->AddRef((IUnknown *)support);
        t->support = support;
    }
    if (book) {
        ((IUnknown *)book)->lpVtbl->AddRef((IUnknown *)book);
        t->book = (IUnknown *)book;
    }
    stream->lpVtbl->AddRef(stream);
    t->stream = stream;
    message->lpVtbl->AddRef(message);
    t->message = message;
    *out = &t->iface;
    return S_OK;
}

STDMETHODIMP OpenTnefStream(LPVOID support, LPSTREAM stream, LPTSTR name, ULONG flags, LPMESSAGE message, WORD key, LPITNEF *out)
{
    return tnef_open(support, stream, name, flags, message, key, NULL, FALSE, out);
}

STDMETHODIMP OpenTnefStreamEx(LPVOID support, LPSTREAM stream, LPTSTR name, ULONG flags, LPMESSAGE message, WORD key, LPADRBOOK book, LPITNEF *out)
{
    return tnef_open(support, stream, name, flags, message, key, book, TRUE, out);
}
