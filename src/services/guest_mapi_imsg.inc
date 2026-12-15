/* mapi32 OpenIMsgSession／CloseIMsgSession／OpenIMsgOnIStg／GetAttribIMsgOnIStg／SetAttribIMsgOnIStg：以 IStorage 承載的
   IMessage（.msg 檔案格式，MS-OXMSG）。由 guest_mapi_packed.c 包含（需在 guest_mapi_table.inc 之後）。
   設計決策與限制：
   - 屬性放在記憶體內的 IPropData（CreateIProp 的實作：存取旗標、墓碑、字串互轉、IStream 都沿用），開啟時由儲存體載入；
     訊息 SaveChanges 時寫回 __properties_version1.0（頂層 32、內嵌 24、收件者／附件 8 位元組標頭，之後每屬性 16 位元組項目）
     與 __substg1.0_<標籤> 值串流：字串串流不含結尾 NUL、項目大小含 NUL；多值固定長度為一個陣列串流；多值字串／二進位
     另有長度串流（字串每筆 4 位元組、含 NUL；二進位每筆 8 位元組）與 -<索引> 值串流。空字串屬性不寫入（格式要求至少一個字元）；
     PT_SVREID 等無法以 SPropValue 表示的型別讀取時略過；值串流缺少時該屬性略過。
   - 屬性旗標：PROPATTR_MANDATORY 對應不可刪除，PROPATTR_WRITEABLE 對應 IPROP_READWRITE（三個位元都沒有時視為可讀寫）；
     PROPATTR_READABLE 一律成立（不支援不可讀的屬性）。
   - 收件者與附件表以 CreateTable 的 ITableData 承載（索引欄 PR_ROWID／PR_ATTACH_NUM，附件列另有 PR_INSTANCE_KEY，
     不含 PR_ATTACH_DATA_BIN／PR_ATTACH_DATA_OBJ）。收件者子儲存體以 PR_ROWID 命名，ModifyRecipients 立即反映在表上，
     訊息 SaveChanges 時重寫全部收件者。附件子儲存體以 PR_ATTACH_NUM 命名；附件 SaveChanges 寫自己的子儲存體，
     附件表的新增／更新與 DeleteAttach 在訊息 SaveChanges 時才生效（DeleteAttach 後 OpenAttach 立即傳回 MAPI_E_NOT_FOUND）。
     本次開啟建立而訊息未儲存的附件，於訊息釋放時移除其子儲存體；刪除時仍開啟中的附件，在關閉後的下次儲存或釋放時移除。
   - 內嵌訊息（PR_ATTACH_DATA_OBJ 以 IID_IMessage 開啟）與自訂附件儲存體（IID_IStorage）都位於附件的 __substg1.0_3701000D；
     PT_OBJECT 項目的大小欄為 0xFFFFFFFF，保留欄依 PR_ATTACH_METHOD 為 1（內嵌訊息）或 4（ATTACH_OLE）。
   - 具名屬性對應只存在頂層的 __nameid_version1.0，附件與內嵌訊息共用頂層的名稱表；ID 必須是 0x8000＋連續索引，
     載入遇到不連續或損毀的項目時其後不再載入。名稱對 ID 的雜湊串流以 CRC-32（反射多項式 0xEDB88320、初值 0、
     不做最終反相）計算 UTF-16LE 名稱，PS_INTERNET_HEADERS 先轉小寫（ASCII）；只寫有項目的雜湊串流。
   - 同一棵訊息樹（頂層、附件、內嵌訊息）共用頂層的一把鎖；鎖的順序為工作階段鎖 → 樹鎖 → 屬性物件鎖。
     CloseIMsgSession 釋放工作階段內每棵樹已開啟的儲存體，之後這些物件的方法傳回 MAPI_E_INVALID_OBJECT，物件仍由 Release 釋放。
   - 不在訊息存放區中：SubmitMessage 傳回 MAPI_E_NO_SUPPORT；SetReadFlag 只更新 PR_MESSAGE_FLAGS（SUPPRESS_RECEIPT＋
     GENERATE_RECEIPT_ONLY 清除 PR_READ_RECEIPT_REQUESTED），不送回條、不自動儲存。
   - CopyTo／CopyProps：屬性沿用 IPropData 的複製；目的物件支援 IMessage 時一併複製收件者（ModifyRecipients(0)）與附件
     （CreateAttach＋屬性＋資料物件＋SaveChanges），附件資料物件遞迴複製內嵌訊息或以 IStorage::CopyTo 複製自訂儲存體。
     MAPI_NOREPLACE 時目的已有收件者／附件／資料物件就略過該部分；附件的 PR_ATTACH_NUM 不複製。具名屬性（含收件者列）
     依名稱換成目的物件的 ID（GetIDsFromNames(MAPI_CREATE)）。
   - OpenIMsgOnIStg 的三個配置器可省略，改由支援物件的 IMAPISupport::GetMemAllocRoutines 取得；以 MAPI_UNICODE 開啟的頂層訊息
     在 PR_STORE_SUPPORT_MASK（唯讀）加上 STORE_UNICODE_OK。收件者存檔時不保留各屬性的 PROPATTR 旗標（一律可讀寫）。
   - 收件者／附件表的異動會在持有樹鎖時同步送出通知；接收端可重入本樹，但不可在通知中等待另一條需要本樹的執行緒。 */
#include <imessage.h>

enum {
    MSG_ENTRY = 16,
    MSG_TOP_HEADER = 32,
    MSG_EMBEDDED_HEADER = 24,
    MSG_CHILD_HEADER = 8,
    MSG_CHILD_LIMIT = 2048, /* 每種子儲存體的上限 */
    MSG_NAME = 32,          /* 複合文件元素名稱（含 NUL） */
    MSG_BUCKETS = 0x1f,
    MSG_DATA_OBJ_ID = 0x3701,
};
#define MSG_STREAM_LIMIT 0x7ffffff0u
#define MSG_STORE_UNICODE_OK 0x00040000u /* mapidefs.h 沒有這個常數 */
#define MSG_NO_INDEX ((ULONG)~0u)

static const WCHAR msg_properties_name[] = L"__properties_version1.0";
static const WCHAR msg_nameid_name[] = L"__nameid_version1.0";
static const WCHAR msg_recip_prefix[] = L"__recip_version1.0_#";
static const WCHAR msg_attach_prefix[] = L"__attach_version1.0_#";
static const WCHAR msg_value_prefix[] = L"__substg1.0_";
static const WCHAR msg_data_object_name[] = L"__substg1.0_3701000D";

static const GUID msg_ps_mapi = {0x00020328, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
static const GUID msg_ps_public = {0x00020329, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
static const GUID msg_ps_internet = {0x00020386, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
static const GUID msg_iid_prop = {0x00020303, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
static const GUID msg_iid_message = {0x00020307, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
static const GUID msg_iid_storage = {0x0000000b, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};

/* ---------- 位元組、名稱與串流 ---------- */

static void msg_put32(BYTE *at, ULONG value)
{
    at[0] = (BYTE)value;
    at[1] = (BYTE)(value >> 8);
    at[2] = (BYTE)(value >> 16);
    at[3] = (BYTE)(value >> 24);
}

static ULONG msg_get32(const BYTE *at) { return (ULONG)at[0] | (ULONG)at[1] << 8 | (ULONG)at[2] << 16 | (ULONG)at[3] << 24; }

static WCHAR *msg_text(WCHAR *at, const WCHAR *text)
{
    while (*text) *at++ = *text++;
    *at = 0;
    return at;
}

static WCHAR *msg_hex(WCHAR *at, ULONG value)
{
    static const WCHAR digits[] = L"0123456789ABCDEF";
    for (int shift = 28; shift >= 0; shift -= 4) *at++ = digits[(value >> shift) & 15];
    *at = 0;
    return at;
}

/* prefix＋8 位大寫十六進位 */
static void msg_named(WCHAR name[MSG_NAME], const WCHAR *prefix, ULONG value) { msg_hex(msg_text(name, prefix), value); }

/* 值串流名稱；index 不為 MSG_NO_INDEX 時加上 -<索引> */
static void msg_value_name(WCHAR name[MSG_NAME], ULONG tag, ULONG index)
{
    WCHAR *at = msg_hex(msg_text(name, msg_value_prefix), tag);
    if (index != MSG_NO_INDEX) msg_hex(msg_text(at, L"-"), index);
}

static BOOL msg_prefixed(const WCHAR *name, const WCHAR *prefix)
{
    while (*prefix)
        if (*name++ != *prefix++) return FALSE;
    return TRUE;
}

/* name 為 prefix 加上恰好 8 位十六進位時傳回 TRUE */
static BOOL msg_numbered(const WCHAR *name, const WCHAR *prefix, ULONG *value)
{
    if (!msg_prefixed(name, prefix)) return FALSE;
    while (*prefix) ++prefix, ++name;
    ULONG v = 0;
    for (int i = 0; i < 8; ++i) {
        const WCHAR c = name[i];
        ULONG digit;
        if (c >= L'0' && c <= L'9') digit = (ULONG)(c - L'0');
        else if (c >= L'A' && c <= L'F') digit = (ULONG)(c - L'A' + 10);
        else if (c >= L'a' && c <= L'f') digit = (ULONG)(c - L'a' + 10);
        else return FALSE;
        v = v << 4 | digit;
    }
    if (name[8]) return FALSE;
    *value = v;
    return TRUE;
}

/* 儲存體錯誤碼轉成 MAPI 錯誤碼 */
static HRESULT msg_scode(HRESULT hr) { return FAILED(hr) && HRESULT_FACILITY(hr) == FACILITY_STORAGE ? MapStorageSCode(hr) : hr; }

/* 讀取整個串流；緩衝區多配置 2 個零位元組，字串值因此自帶結尾。呼叫端以 HeapFree 釋放 */
static HRESULT msg_read(IStorage *stg, const WCHAR *name, BYTE **data, ULONG *size)
{
    *data = NULL;
    *size = 0;
    IStream *stream = NULL;
    HRESULT hr = stg->lpVtbl->OpenStream(stg, name, NULL, STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &stream);
    if (FAILED(hr)) return hr;
    STATSTG stat;
    hr = stream->lpVtbl->Stat(stream, &stat, STATFLAG_NONAME);
    if (SUCCEEDED(hr) && stat.cbSize.QuadPart > MSG_STREAM_LIMIT) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    const ULONG total = SUCCEEDED(hr) ? (ULONG)stat.cbSize.QuadPart : 0;
    BYTE *buffer = NULL;
    if (SUCCEEDED(hr)) {
        buffer = HeapAlloc(GetProcessHeap(), 0, total + 2);
        if (!buffer) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    }
    ULONG done = 0;
    while (SUCCEEDED(hr) && done < total) {
        ULONG got = 0;
        hr = stream->lpVtbl->Read(stream, buffer + done, total - done, &got);
        if (SUCCEEDED(hr) && (!got || got > total - done)) break;
        if (SUCCEEDED(hr)) done += got;
    }
    stream->lpVtbl->Release(stream);
    if (FAILED(hr)) {
        HeapFree(GetProcessHeap(), 0, buffer);
        return hr;
    }
    buffer[done] = buffer[done + 1] = 0;
    *data = buffer;
    *size = done;
    return S_OK;
}

/* 建立（取代）串流並寫入 */
static HRESULT msg_write(IStorage *stg, const WCHAR *name, const void *data, ULONG size)
{
    IStream *stream = NULL;
    HRESULT hr = stg->lpVtbl->CreateStream(stg, name, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &stream);
    if (FAILED(hr)) return hr;
    ULONG done = 0;
    while (SUCCEEDED(hr) && done < size) {
        ULONG put = 0;
        hr = stream->lpVtbl->Write(stream, (const BYTE *)data + done, size - done, &put);
        if (SUCCEEDED(hr) && (!put || put > size - done)) hr = STG_E_WRITEFAULT;
        if (SUCCEEDED(hr)) done += put;
    }
    stream->lpVtbl->Release(stream);
    return hr;
}

typedef struct MsgNumbers {
    ULONG *items;
    ULONG count, capacity;
} MsgNumbers;

/* 列出 prefix＋8 位十六進位命名、型別為 type 的子元素編號，遞增排序 */
static HRESULT msg_list(IStorage *stg, const WCHAR *prefix, DWORD type, MsgNumbers *out)
{
    *out = (MsgNumbers){NULL, 0, 0};
    IEnumSTATSTG *e = NULL;
    HRESULT hr = stg->lpVtbl->EnumElements(stg, 0, NULL, 0, &e);
    if (FAILED(hr)) return hr;
    STATSTG stat;
    ULONG got = 0;
    while (SUCCEEDED(hr) && e->lpVtbl->Next(e, 1, &stat, &got) == S_OK && got == 1) {
        ULONG number;
        if (stat.type == type && stat.pwcsName && msg_numbered(stat.pwcsName, prefix, &number)) {
            if (!prop_grow((void **)&out->items, &out->capacity, out->count + 1, sizeof(ULONG))) hr = MAPI_E_NOT_ENOUGH_MEMORY;
            else out->items[out->count++] = number;
        }
        CoTaskMemFree(stat.pwcsName);
    }
    e->lpVtbl->Release(e);
    if (FAILED(hr)) {
        HeapFree(GetProcessHeap(), 0, out->items);
        *out = (MsgNumbers){NULL, 0, 0};
        return hr;
    }
    for (ULONG i = 1; i < out->count; ++i) {
        const ULONG v = out->items[i];
        ULONG k = i;
        while (k && out->items[k - 1] > v) {
            out->items[k] = out->items[k - 1];
            --k;
        }
        out->items[k] = v;
    }
    return S_OK;
}

/* 刪除名稱以 prefix 開頭、型別為 type 的全部子元素（先列舉完再刪除） */
static HRESULT msg_purge(IStorage *stg, const WCHAR *prefix, DWORD type)
{
    IEnumSTATSTG *e = NULL;
    HRESULT hr = stg->lpVtbl->EnumElements(stg, 0, NULL, 0, &e);
    if (FAILED(hr)) return hr;
    WCHAR (*names)[MSG_NAME] = NULL;
    ULONG count = 0, capacity = 0;
    STATSTG stat;
    ULONG got = 0;
    while (SUCCEEDED(hr) && e->lpVtbl->Next(e, 1, &stat, &got) == S_OK && got == 1) {
        if (stat.type == type && stat.pwcsName && msg_prefixed(stat.pwcsName, prefix)) {
            ULONG length = 0;
            while (stat.pwcsName[length]) ++length;
            if (length < MSG_NAME) {
                if (!prop_grow((void **)&names, &capacity, count + 1, sizeof(*names))) hr = MAPI_E_NOT_ENOUGH_MEMORY;
                else copy_bytes((BYTE *)names[count++], (const BYTE *)stat.pwcsName, (length + 1) * sizeof(WCHAR));
            }
        }
        CoTaskMemFree(stat.pwcsName);
    }
    e->lpVtbl->Release(e);
    for (ULONG i = 0; SUCCEEDED(hr) && i < count; ++i) {
        const HRESULT destroyed = stg->lpVtbl->DestroyElement(stg, names[i]);
        if (FAILED(destroyed) && destroyed != STG_E_FILENOTFOUND) hr = destroyed;
    }
    HeapFree(GetProcessHeap(), 0, names);
    return hr;
}

/* ---------- 屬性值的寫入 ---------- */

static ULONG msg_multi_width(ULONG base)
{
    switch (base) {
    case PT_I2: return 2;
    case PT_LONG: case PT_R4: return 4;
    case PT_DOUBLE: case PT_CURRENCY: case PT_APPTIME: case PT_SYSTIME: case PT_I8: return 8;
    case PT_CLSID: return sizeof(GUID);
    default: return 0;
    }
}

/* 多值：固定長度寫成一個陣列串流；字串／二進位寫長度串流與各值的 -<索引> 串流。*size 為項目的大小欄；S_FALSE：不寫入 */
static HRESULT msg_put_multi(IStorage *stg, const SPropValue *v, ULONG *size)
{
    const ULONG tag = v->ulPropTag, base = PROP_TYPE(tag) & ~MV_FLAG, count = v->Value.MVl.cValues;
    const ULONG width = msg_multi_width(base);
    if (!count || (!width && base != PT_STRING8 && base != PT_UNICODE && base != PT_BINARY)) return S_FALSE;
    WCHAR name[MSG_NAME];
    msg_value_name(name, tag, MSG_NO_INDEX);
    ULONG bytes;
    if (width) {
        if (!product(count, width, &bytes) || bytes > MSG_STREAM_LIMIT) return MAPI_E_NOT_ENOUGH_MEMORY;
        *size = bytes;
        return msg_write(stg, name, v->Value.MVl.lpl, bytes);
    }
    const ULONG step = base == PT_BINARY ? 8 : 4;
    if (!product(count, step, &bytes) || bytes > MSG_STREAM_LIMIT) return MAPI_E_NOT_ENOUGH_MEMORY;
    BYTE *lengths = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, bytes);
    if (!lengths) return MAPI_E_NOT_ENOUGH_MEMORY;
    HRESULT hr = S_OK;
    for (ULONG i = 0; SUCCEEDED(hr) && i < count; ++i) {
        const void *data;
        ULONG length;
        if (base == PT_BINARY) {
            data = v->Value.MVbin.lpbin[i].lpb;
            length = v->Value.MVbin.lpbin[i].cb;
        } else if (base == PT_STRING8) {
            const char *text = v->Value.MVszA.lppszA[i] ? v->Value.MVszA.lppszA[i] : "";
            data = text;
            length = (ULONG)lstrlenA(text) + 1; /* 長度串流與值串流都含結尾 NUL */
        } else {
            const WCHAR *text = v->Value.MVszW.lppszW[i] ? v->Value.MVszW.lppszW[i] : L"";
            const ULONG chars = (ULONG)lstrlenW(text) + 1;
            if (chars > MSG_STREAM_LIMIT / sizeof(WCHAR)) hr = MAPI_E_NOT_ENOUGH_MEMORY;
            data = text;
            length = chars * (ULONG)sizeof(WCHAR);
        }
        if (FAILED(hr)) break;
        if (length && !data) length = 0;
        msg_put32(lengths + i * step, length);
        WCHAR item[MSG_NAME];
        msg_value_name(item, tag, i);
        hr = msg_write(stg, item, data, length);
    }
    if (SUCCEEDED(hr)) hr = msg_write(stg, name, lengths, bytes);
    HeapFree(GetProcessHeap(), 0, lengths);
    if (SUCCEEDED(hr)) *size = bytes;
    return hr;
}

/* 寫入一個屬性的值串流並填好 16 位元組項目；S_FALSE：此屬性不寫入 */
static HRESULT msg_put_value(IStorage *stg, const SPropValue *v, ULONG attributes, ULONG object_reserved, BYTE *entry)
{
    const ULONG tag = v->ulPropTag, type = PROP_TYPE(tag);
    for (unsigned i = 0; i < MSG_ENTRY; ++i) entry[i] = 0;
    msg_put32(entry, tag);
    msg_put32(entry + 4, attributes);
    WCHAR name[MSG_NAME];
    msg_value_name(name, tag, MSG_NO_INDEX);
    ULONG size = 0;
    HRESULT hr = S_OK;
    switch (type) {
    case PT_I2: copy_bytes(entry + 8, (const BYTE *)&v->Value.i, 2); return S_OK;
    case PT_BOOLEAN: entry[8] = v->Value.b ? 1 : 0; return S_OK;
    case PT_LONG: case PT_R4: case PT_ERROR: copy_bytes(entry + 8, (const BYTE *)&v->Value.l, 4); return S_OK;
    case PT_DOUBLE: case PT_CURRENCY: case PT_APPTIME: case PT_SYSTIME: case PT_I8:
        copy_bytes(entry + 8, (const BYTE *)&v->Value.li, 8);
        return S_OK;
    case PT_OBJECT:
        msg_put32(entry + 8, 0xffffffffu);
        msg_put32(entry + 12, object_reserved);
        return S_OK;
    case PT_STRING8: {
        const int length = v->Value.lpszA ? lstrlenA(v->Value.lpszA) : 0;
        if (length <= 0) return S_FALSE;
        hr = msg_write(stg, name, v->Value.lpszA, (ULONG)length);
        size = (ULONG)length + 1;
        break;
    }
    case PT_UNICODE: {
        const int length = v->Value.lpszW ? lstrlenW(v->Value.lpszW) : 0;
        if (length <= 0) return S_FALSE;
        if ((ULONG)length >= MSG_STREAM_LIMIT / sizeof(WCHAR)) return MAPI_E_NOT_ENOUGH_MEMORY;
        hr = msg_write(stg, name, v->Value.lpszW, (ULONG)length * (ULONG)sizeof(WCHAR));
        size = ((ULONG)length + 1) * (ULONG)sizeof(WCHAR);
        break;
    }
    case PT_BINARY:
        if (v->Value.bin.cb && !v->Value.bin.lpb) return S_FALSE;
        hr = msg_write(stg, name, v->Value.bin.lpb, v->Value.bin.cb);
        size = v->Value.bin.cb;
        break;
    case PT_CLSID:
        if (!v->Value.lpguid) return S_FALSE;
        hr = msg_write(stg, name, v->Value.lpguid, sizeof(GUID));
        size = sizeof(GUID);
        break;
    default:
        if (!(type & MV_FLAG)) return S_FALSE;
        hr = msg_put_multi(stg, v, &size);
        if (hr != S_OK) return hr;
        break;
    }
    if (FAILED(hr)) return hr;
    msg_put32(entry + 8, size);
    return S_OK;
}

/* 寫入一個物件：清除舊的值串流後寫各屬性，最後寫屬性串流。attributes 為 NULL 時一律可讀寫 */
static HRESULT msg_put_props(IStorage *stg, const SPropValue *props, const ULONG *attributes, ULONG count, const BYTE *header,
                             ULONG header_size, ULONG object_reserved)
{
    HRESULT hr = msg_purge(stg, msg_value_prefix, STGTY_STREAM);
    ULONG bytes = 0;
    if (SUCCEEDED(hr) && (!product(count, MSG_ENTRY, &bytes) || bytes > MSG_STREAM_LIMIT - header_size)) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    BYTE *stream = NULL;
    if (SUCCEEDED(hr)) {
        stream = HeapAlloc(GetProcessHeap(), 0, header_size + bytes);
        if (!stream) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    }
    ULONG used = header_size;
    if (SUCCEEDED(hr)) copy_bytes(stream, header, header_size);
    for (ULONG i = 0; SUCCEEDED(hr) && i < count; ++i) {
        const ULONG flags = attributes ? attributes[i] : PROPATTR_READABLE | PROPATTR_WRITEABLE;
        const HRESULT put = msg_put_value(stg, &props[i], flags, object_reserved, stream + used);
        if (put == S_OK) used += MSG_ENTRY;
        else if (FAILED(put)) hr = put;
    }
    if (SUCCEEDED(hr)) hr = msg_write(stg, msg_properties_name, stream, used);
    HeapFree(GetProcessHeap(), 0, stream);
    return hr;
}

/* 寫入 IPropData 的現存屬性（值直接指向其記憶體，整段持有其鎖） */
static HRESULT msg_save_core(IStorage *stg, PropData *core, const BYTE *header, ULONG header_size, ULONG object_reserved)
{
    EnterCriticalSection(&core->lock);
    ULONG bytes = 0;
    SPropValue *props = NULL;
    ULONG *attributes = NULL;
    HRESULT hr = product(core->count ? core->count : 1, sizeof(SPropValue), &bytes) ? S_OK : MAPI_E_NOT_ENOUGH_MEMORY;
    if (SUCCEEDED(hr)) {
        props = HeapAlloc(GetProcessHeap(), 0, bytes);
        attributes = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)(core->count ? core->count : 1) * sizeof(ULONG));
        if (!props || !attributes) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    }
    ULONG n = 0;
    for (ULONG i = 0; SUCCEEDED(hr) && i < core->count; ++i) {
        const PropDataItem *item = &core->items[i];
        if (item->deleted) continue;
        if (item->value) {
            props[n] = *item->value;
        } else if (PROP_TYPE(item->tag) == PT_OBJECT) {
            props[n].ulPropTag = item->tag;
            props[n].dwAlignPad = 0;
            props[n].Value.li.QuadPart = 0;
        } else {
            continue;
        }
        attributes[n++] = PROPATTR_READABLE | (item->access & IPROP_READWRITE ? PROPATTR_WRITEABLE : 0) |
                          (item->mandatory ? PROPATTR_MANDATORY : 0);
    }
    if (SUCCEEDED(hr)) hr = msg_put_props(stg, props, attributes, n, header, header_size, object_reserved);
    LeaveCriticalSection(&core->lock);
    HeapFree(GetProcessHeap(), 0, props);
    HeapFree(GetProcessHeap(), 0, attributes);
    return hr;
}

/* ---------- 屬性值的讀取 ---------- */

/* 多值；S_FALSE：略過 */
static HRESULT msg_get_multi(IStorage *stg, ULONG tag, SPropValue *v, BYTE **blob)
{
    const ULONG base = PROP_TYPE(tag) & ~MV_FLAG, width = msg_multi_width(base);
    if (!width && base != PT_STRING8 && base != PT_UNICODE && base != PT_BINARY) return S_FALSE;
    WCHAR name[MSG_NAME];
    msg_value_name(name, tag, MSG_NO_INDEX);
    BYTE *data = NULL;
    ULONG size = 0;
    HRESULT hr = msg_read(stg, name, &data, &size);
    if (hr == STG_E_FILENOTFOUND) return S_FALSE;
    if (FAILED(hr)) return hr;
    if (width) {
        const ULONG count = size / width;
        if (!count) {
            HeapFree(GetProcessHeap(), 0, data);
            return S_FALSE;
        }
        v->Value.MVl.cValues = count; /* 各多值陣列的版面都是 { ULONG cValues; 指標 } */
        v->Value.MVl.lpl = (LONG *)(void *)data;
        *blob = data;
        return S_OK;
    }
    const ULONG step = base == PT_BINARY ? 8 : 4, count = size / step;
    HeapFree(GetProcessHeap(), 0, data); /* 長度以各值串流的實際大小為準 */
    if (!count) return S_FALSE;
    BYTE **parts = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (SIZE_T)count * sizeof(*parts));
    ULONG *sizes = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (SIZE_T)count * sizeof(*sizes));
    if (!parts || !sizes) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    const ULONG slot = base == PT_BINARY ? (ULONG)sizeof(SBinary) : (ULONG)sizeof(void *);
    ULONG total = 0;
    if (SUCCEEDED(hr) && (!product(count, slot, &total) || total > MSG_STREAM_LIMIT)) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    for (ULONG i = 0; SUCCEEDED(hr) && i < count; ++i) {
        WCHAR item[MSG_NAME];
        msg_value_name(item, tag, i);
        hr = msg_read(stg, item, &parts[i], &sizes[i]);
        if (hr == STG_E_FILENOTFOUND) hr = S_OK; /* 缺少的值視為空值 */
        if (SUCCEEDED(hr) && base == PT_UNICODE) sizes[i] &= ~1u;
        if (SUCCEEDED(hr) && (total > MSG_STREAM_LIMIT - 2 || sizes[i] > MSG_STREAM_LIMIT - 2 - total)) hr = MAPI_E_NOT_ENOUGH_MEMORY;
        if (SUCCEEDED(hr)) total += sizes[i] + 2;
    }
    BYTE *out = NULL;
    if (SUCCEEDED(hr)) {
        out = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, total ? total : 1);
        if (!out) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    }
    if (SUCCEEDED(hr)) {
        ULONG at = count * slot;
        for (ULONG i = 0; i < count; ++i) {
            BYTE *value = out + at;
            if (parts[i]) copy_bytes(value, parts[i], sizes[i]);
            if (base == PT_BINARY) {
                ((SBinary *)(void *)out)[i].cb = sizes[i];
                ((SBinary *)(void *)out)[i].lpb = value;
            } else {
                ((void **)(void *)out)[i] = value; /* 後面已清零，字串自帶結尾 */
            }
            at += sizes[i] + 2;
        }
        if (base == PT_BINARY) v->Value.MVbin.lpbin = (SBinary *)(void *)out;
        else if (base == PT_STRING8) v->Value.MVszA.lppszA = (LPSTR *)(void *)out;
        else v->Value.MVszW.lppszW = (LPWSTR *)(void *)out;
        v->Value.MVl.cValues = count;
        *blob = out;
    }
    for (ULONG i = 0; parts && i < count; ++i) HeapFree(GetProcessHeap(), 0, parts[i]);
    HeapFree(GetProcessHeap(), 0, parts);
    HeapFree(GetProcessHeap(), 0, sizes);
    return hr;
}

/* 讀取一個 16 位元組項目的值；S_FALSE：略過。*blob 為值資料（呼叫端以 HeapFree 釋放） */
static HRESULT msg_get_value(IStorage *stg, const BYTE *entry, SPropValue *v, BYTE **blob)
{
    const ULONG tag = msg_get32(entry), type = PROP_TYPE(tag);
    *blob = NULL;
    v->ulPropTag = tag;
    v->dwAlignPad = 0;
    v->Value.li.QuadPart = 0;
    switch (type) {
    case PT_I2: copy_bytes((BYTE *)&v->Value.i, entry + 8, 2); return S_OK;
    case PT_BOOLEAN: v->Value.b = entry[8] ? 1 : 0; return S_OK;
    case PT_LONG: case PT_R4: case PT_ERROR: copy_bytes((BYTE *)&v->Value.l, entry + 8, 4); return S_OK;
    case PT_DOUBLE: case PT_CURRENCY: case PT_APPTIME: case PT_SYSTIME: case PT_I8:
        copy_bytes((BYTE *)&v->Value.li, entry + 8, 8);
        return S_OK;
    case PT_OBJECT: return S_OK;
    case PT_STRING8: case PT_UNICODE: case PT_BINARY: case PT_CLSID: break;
    default: return type & MV_FLAG ? msg_get_multi(stg, tag, v, blob) : S_FALSE;
    }
    WCHAR name[MSG_NAME];
    msg_value_name(name, tag, MSG_NO_INDEX);
    BYTE *data = NULL;
    ULONG size = 0;
    const HRESULT hr = msg_read(stg, name, &data, &size);
    if (hr == STG_E_FILENOTFOUND) return S_FALSE;
    if (FAILED(hr)) return hr;
    switch (type) {
    case PT_STRING8: v->Value.lpszA = (LPSTR)data; break;
    case PT_UNICODE:
        data[size & ~1u] = data[(size & ~1u) + 1] = 0;
        v->Value.lpszW = (LPWSTR)(void *)data;
        break;
    case PT_BINARY:
        v->Value.bin.cb = size;
        v->Value.bin.lpb = data;
        break;
    default: /* PT_CLSID */
        if (size < sizeof(GUID)) {
            HeapFree(GetProcessHeap(), 0, data);
            return S_FALSE;
        }
        v->Value.lpguid = (LPGUID)(void *)data;
        break;
    }
    *blob = data;
    return S_OK;
}

/* 以檔案中的屬性旗標放入一筆值（PT_OBJECT 為佔位）；載入的屬性為 CLEAN */
static HRESULT msg_core_put(PropData *core, const SPropValue *v, ULONG attributes)
{
    LPSPropValue stored = NULL;
    if (PROP_TYPE(v->ulPropTag) != PT_OBJECT) {
        const SCODE sc = prop_store_value(core, v, &stored);
        if (FAILED(sc)) return sc;
    }
    EnterCriticalSection(&core->lock);
    PropDataItem *item = prop_claim(core, PROP_ID(v->ulPropTag));
    if (item) {
        if (item->value) core->release(item->value);
        item->value = stored;
        item->tag = v->ulPropTag;
        item->deleted = FALSE;
        item->mandatory = (attributes & PROPATTR_MANDATORY) != 0;
        const BOOL writable = (attributes & PROPATTR_WRITEABLE) ||
                              !(attributes & (PROPATTR_MANDATORY | PROPATTR_READABLE | PROPATTR_WRITEABLE));
        item->access = (writable ? IPROP_READWRITE : IPROP_READONLY) | IPROP_CLEAN;
    }
    LeaveCriticalSection(&core->lock);
    if (!item) {
        if (stored) core->release(stored);
        return MAPI_E_NOT_ENOUGH_MEMORY;
    }
    return S_OK;
}

/* 由 stg 載入屬性串流；header 不為 NULL 時取回標頭。skip_id 不為 0 時略過該 ID（附件表列不載入附件資料）。
   S_FALSE：沒有屬性串流 */
static HRESULT msg_load_props(IStorage *stg, PropData *core, ULONG header_size, BYTE *header, ULONG skip_id)
{
    BYTE *data = NULL;
    ULONG size = 0;
    HRESULT hr = msg_read(stg, msg_properties_name, &data, &size);
    if (hr == STG_E_FILENOTFOUND) return S_FALSE;
    if (FAILED(hr)) return hr;
    if (size < header_size) {
        HeapFree(GetProcessHeap(), 0, data);
        return MAPI_E_CORRUPT_DATA;
    }
    if (header) copy_bytes(header, data, header_size);
    for (ULONG at = header_size; SUCCEEDED(hr) && size - at >= MSG_ENTRY; at += MSG_ENTRY) {
        if (skip_id && PROP_ID(msg_get32(data + at)) == skip_id) continue;
        SPropValue v;
        BYTE *blob = NULL;
        const HRESULT got = msg_get_value(stg, data + at, &v, &blob);
        if (got == S_OK) hr = msg_core_put(core, &v, msg_get32(data + at + 4));
        else if (FAILED(got)) hr = got;
        HeapFree(GetProcessHeap(), 0, blob);
    }
    HeapFree(GetProcessHeap(), 0, data);
    return hr;
}

/* ---------- 具名屬性對應 ---------- */

/* 字串名稱的雜湊：CRC-32（反射 0xEDB88320、初值 0、無最終反相），PS_INTERNET_HEADERS 先轉 ASCII 小寫 */
static ULONG msg_name_crc(const GUID *set, const WCHAR *text, ULONG chars)
{
    const BOOL lower = prop_same_guid(set, &msg_ps_internet);
    ULONG crc = 0;
    for (ULONG i = 0; i < chars; ++i) {
        WCHAR c = text[i];
        if (lower && c >= L'A' && c <= L'Z') c = (WCHAR)(c + 32);
        const BYTE bytes[2] = {(BYTE)c, (BYTE)(c >> 8)};
        for (unsigned b = 0; b < 2; ++b) {
            crc ^= bytes[b];
            for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
        }
    }
    return crc;
}

/* 呼叫時須持名稱表擁有者的鎖。S_FALSE：沒有對應儲存體 */
static HRESULT msg_load_names(IStorage *root, PropData *h)
{
    IStorage *map = NULL;
    HRESULT hr = root->lpVtbl->OpenStorage(root, msg_nameid_name, NULL, STGM_READ | STGM_SHARE_EXCLUSIVE, NULL, 0, &map);
    if (hr == STG_E_FILENOTFOUND) return S_FALSE;
    if (FAILED(hr)) return hr;
    BYTE *guids = NULL, *entries = NULL, *strings = NULL;
    ULONG guid_size = 0, entry_size = 0, string_size = 0;
    hr = msg_read(map, L"__substg1.0_00020102", &guids, &guid_size);
    if (hr == STG_E_FILENOTFOUND) hr = S_OK;
    if (SUCCEEDED(hr)) {
        hr = msg_read(map, L"__substg1.0_00030102", &entries, &entry_size);
        if (hr == STG_E_FILENOTFOUND) hr = S_OK;
    }
    if (SUCCEEDED(hr)) {
        hr = msg_read(map, L"__substg1.0_00040102", &strings, &string_size);
        if (hr == STG_E_FILENOTFOUND) hr = S_OK;
    }
    map->lpVtbl->Release(map);
    const ULONG guid_count = guid_size / sizeof(GUID), entry_count = entries ? entry_size / 8 : 0;
    for (ULONG i = 0; SUCCEEDED(hr) && i < entry_count; ++i) {
        const ULONG key = msg_get32(entries + i * 8), info = msg_get32(entries + i * 8 + 4);
        const ULONG kind = info & 1, guid_index = (info >> 1) & 0x7fff;
        if (info >> 16 != i || h->name_count != i) break; /* ID 必須是 0x8000＋連續索引 */
        GUID guid;
        if (guid_index == 1) guid = msg_ps_mapi;
        else if (guid_index == 2) guid = msg_ps_public;
        else if (guid_index >= 3 && guid_index - 3 < guid_count) copy_bytes((BYTE *)&guid, guids + (guid_index - 3) * sizeof(GUID), sizeof(GUID));
        else break;
        MAPINAMEID name = {&guid, kind ? MNID_STRING : MNID_ID, {0}};
        WCHAR *text = NULL;
        if (kind) {
            if (!strings || key > string_size || string_size - key < 4) break;
            const ULONG length = msg_get32(strings + key);
            if (length > string_size - key - 4) break;
            text = HeapAlloc(GetProcessHeap(), 0, (length / 2 + 1) * sizeof(WCHAR));
            if (!text) {
                hr = MAPI_E_NOT_ENOUGH_MEMORY;
                break;
            }
            copy_bytes((BYTE *)text, strings + key + 4, length / 2 * 2);
            text[length / 2] = 0;
            name.Kind.lpwstrName = text;
        } else {
            name.Kind.lID = (LONG)key;
        }
        prop_name_add(h, &name, &hr);
        HeapFree(GetProcessHeap(), 0, text);
    }
    HeapFree(GetProcessHeap(), 0, guids);
    HeapFree(GetProcessHeap(), 0, entries);
    HeapFree(GetProcessHeap(), 0, strings);
    return hr;
}

/* 呼叫時須持名稱表擁有者的鎖。重建 __nameid_version1.0：GUID、項目、字串串流與名稱對 ID 的雜湊串流 */
static HRESULT msg_save_names(IStorage *root, PropData *h)
{
    const ULONG n = h->name_count;
    ULONG string_size = 0;
    HRESULT hr = S_OK;
    for (ULONG i = 0; i < n && SUCCEEDED(hr); ++i) {
        if (h->names[i].kind != MNID_STRING) continue;
        const ULONG bytes = (ULONG)lstrlenW(h->names[i].text) * (ULONG)sizeof(WCHAR), step = (4 + bytes + 3) & ~3u;
        if (bytes > MSG_STREAM_LIMIT / 2 || step > MSG_STREAM_LIMIT - string_size) hr = MAPI_E_NOT_ENOUGH_MEMORY;
        else string_size += step;
    }
    GUID *guids = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)(n ? n : 1) * sizeof(GUID));
    BYTE *entries = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)(n ? n : 1) * 8);
    BYTE *strings = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, string_size ? string_size : 1);
    BYTE *bucket = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)(n ? n : 1) * 8);
    if (SUCCEEDED(hr) && (!guids || !entries || !strings || !bucket)) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    ULONG guid_count = 0, offset = 0;
    for (ULONG i = 0; SUCCEEDED(hr) && i < n; ++i) {
        const PropDataName *name = &h->names[i];
        ULONG guid_index;
        if (prop_same_guid(&name->guid, &msg_ps_mapi)) {
            guid_index = 1;
        } else if (prop_same_guid(&name->guid, &msg_ps_public)) {
            guid_index = 2;
        } else {
            ULONG k = 0;
            while (k < guid_count && !prop_same_guid(&guids[k], &name->guid)) ++k;
            if (k == guid_count) guids[guid_count++] = name->guid;
            guid_index = 3 + k;
        }
        if (guid_index > 0x7fff) {
            hr = MAPI_E_TOO_BIG;
            break;
        }
        const ULONG kind = name->kind == MNID_STRING, info = i << 16 | guid_index << 1 | kind;
        ULONG key;
        if (kind) {
            const ULONG chars = (ULONG)lstrlenW(name->text), bytes = chars * (ULONG)sizeof(WCHAR);
            msg_put32(strings + offset, bytes);
            copy_bytes(strings + offset + 4, (const BYTE *)name->text, bytes);
            key = offset;
            offset += (4 + bytes + 3) & ~3u;
            msg_put32(entries + i * 8, key);
            key = msg_name_crc(&name->guid, name->text, chars);
        } else {
            key = (ULONG)name->number;
            msg_put32(entries + i * 8, key);
        }
        msg_put32(entries + i * 8 + 4, info);
    }
    IStorage *map = NULL;
    if (SUCCEEDED(hr))
        hr = root->lpVtbl->CreateStorage(root, msg_nameid_name, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &map);
    if (SUCCEEDED(hr)) hr = msg_write(map, L"__substg1.0_00020102", guids, guid_count * (ULONG)sizeof(GUID));
    if (SUCCEEDED(hr)) hr = msg_write(map, L"__substg1.0_00030102", entries, n * 8);
    if (SUCCEEDED(hr)) hr = msg_write(map, L"__substg1.0_00040102", strings, string_size);
    for (ULONG stream = 0; SUCCEEDED(hr) && stream < MSG_BUCKETS; ++stream) {
        ULONG used = 0;
        for (ULONG i = 0; i < n; ++i) {
            const ULONG info = msg_get32(entries + i * 8 + 4);
            ULONG key = msg_get32(entries + i * 8);
            if (info & 1) key = msg_name_crc(&h->names[i].guid, h->names[i].text, (ULONG)lstrlenW(h->names[i].text));
            if ((key ^ (info & 0xffff)) % MSG_BUCKETS != stream) continue;
            msg_put32(bucket + used, key);
            msg_put32(bucket + used + 4, info);
            used += 8;
        }
        if (!used) continue;
        WCHAR name[MSG_NAME];
        msg_value_name(name, (0x1000 + stream) << 16 | 0x0102, MSG_NO_INDEX);
        hr = msg_write(map, name, bucket, used);
    }
    if (SUCCEEDED(hr)) hr = map->lpVtbl->Commit(map, STGC_DEFAULT);
    if (map) map->lpVtbl->Release(map);
    HeapFree(GetProcessHeap(), 0, guids);
    HeapFree(GetProcessHeap(), 0, entries);
    HeapFree(GetProcessHeap(), 0, strings);
    HeapFree(GetProcessHeap(), 0, bucket);
    return hr;
}

/* ---------- 物件 ---------- */

typedef struct MsgAttach MsgAttach;
typedef struct Msg Msg;

typedef struct MsgRecord {
    ULONG number;
    BOOL committed;  /* 存在於儲存體與附件表（開啟時已存在，或已隨訊息儲存） */
    BOOL saved;      /* 附件已 SaveChanges，待訊息儲存時更新附件表 */
    BOOL deleted;    /* DeleteAttach 後待訊息儲存時移除 */
    LPSPropValue row; /* saved 時的附件表列（訊息配置器的根緩衝區） */
    ULONG row_count;
    ULONG generation; /* 每次附件 SaveChanges 遞增；辨識通知期間是否又儲存過（位址可能重用，不能比較 row） */
    MsgAttach *open; /* 開啟中的附件物件（不持有參考，在樹鎖內設定與清除） */
} MsgRecord;

struct _MSGSESS {
    IMalloc *malloc;
    Msg *first; /* 未釋放的頂層訊息（受 msg_sessions 保護） */
};

struct Msg {
    IMessage iface;
    LONG references;
    Msg *top;                 /* 頂層訊息（自己或祖先） */
    CRITICAL_SECTION tree;    /* 頂層：整棵樹的鎖 */
    volatile LONG closed;     /* 頂層：工作階段已關閉 */
    struct _MSGSESS *session; /* 頂層：所屬工作階段（受 msg_sessions 保護） */
    Msg *next_in_session;
    MsgAttach *parent;        /* 內嵌訊息：所屬附件（持有參考） */
    PropData *core;
    IStorage *storage;        /* 在樹鎖內釋放 */
    IMalloc *malloc;
    IUnknown *support;        /* MAPI 支援物件（只持有參考） */
    MSGCALLRELEASE *callback;
    ULONG caller_data, flags;
    BOOL writable;
    LPALLOCATEBUFFER allocate;
    LPALLOCATEMORE more;
    LPFREEBUFFER release;
    LPTABLEDATA recipients, attachments;
    ULONG next_recipient, next_attachment;
    BOOL settling; /* msg_save 進行中（表格通知期間重入的 SaveChanges 傳回 MAPI_E_BUSY） */
    MsgRecord *records;
    ULONG record_count, record_capacity;
};

struct MsgAttach {
    IAttach iface;
    LONG references;
    Msg *message; /* 持有參考 */
    PropData *core;
    ULONG number;
    IStorage *storage; /* 附件子儲存體：需要時開啟或建立，在樹鎖內設定與釋放 */
    Msg *embedded;     /* 開啟中的內嵌訊息（不持有參考） */
    BOOL writable;
};

static IMessageVtbl msg_vtable;
static IAttachVtbl msg_attach_vtable;
static SRWLOCK msg_sessions = SRWLOCK_INIT;

static const SizedSPropTagArray(6, msg_recipient_columns) = {
    6, {PR_ROWID, PROP_TAG(PT_STRING8, 0x3001), PROP_TAG(PT_STRING8, 0x3003), PROP_TAG(PT_STRING8, 0x3002), PR_RECIPIENT_TYPE, PR_ENTRYID}};
static const SizedSPropTagArray(8, msg_attachment_columns) = {
    8, {PR_ATTACH_NUM, PR_INSTANCE_KEY, PR_RECORD_KEY, PR_RENDERING_POSITION, PR_ATTACH_METHOD, PROP_TAG(PT_STRING8, 0x3704),
        PROP_TAG(PT_STRING8, 0x3707), PROP_TAG(PT_STRING8, 0x3001)}};

static Msg *msg_of(IMessage *iface) { return (Msg *)iface; }
static MsgAttach *msg_attach_of(IAttach *iface) { return (MsgAttach *)iface; }
static CRITICAL_SECTION *msg_lock(Msg *m) { return &m->top->tree; }
static BOOL msg_closed(const Msg *m) { return m->top->closed != 0; }
static HRESULT msg_result(PropData *core, const char *method, HRESULT hr) { return prop_result(core, method, msg_scode(hr)); }

/* 呼叫時須持樹鎖 */
static MsgRecord *msg_record(Msg *m, ULONG number)
{
    for (ULONG i = 0; i < m->record_count; ++i)
        if (m->records[i].number == number) return &m->records[i];
    return NULL;
}

/* 呼叫時須持樹鎖：釋放整棵樹已開啟的儲存體（子儲存體先） */
static void msg_close_tree(Msg *m)
{
    for (ULONG i = 0; i < m->record_count; ++i) {
        MsgAttach *a = m->records[i].open;
        if (!a) continue;
        if (a->embedded) msg_close_tree(a->embedded);
        if (a->storage) {
            a->storage->lpVtbl->Release(a->storage);
            a->storage = NULL;
        }
    }
    if (m->storage) {
        m->storage->lpVtbl->Release(m->storage);
        m->storage = NULL;
    }
}

static HRESULT msg_make_core(Msg *m, PropData *names_owner, const char *component, PropData **out)
{
    LPPROPDATA iface = NULL;
    const SCODE sc = CreateIProp(NULL, m->allocate, m->more, m->release, NULL, &iface);
    if (FAILED(sc)) return sc;
    PropData *d = prop_data(iface);
    d->component = component;
    if (names_owner) {
        names_owner->iface.lpVtbl->AddRef(&names_owner->iface);
        d->names_owner = names_owner;
    }
    *out = d;
    return S_OK;
}

/* 以 props 建立一列放入表格：略過 PT_OBJECT、PT_ERROR、既有索引欄，附件另略過附件資料與 PR_INSTANCE_KEY；
   附加索引欄（附件再加 4 位元組的 PR_INSTANCE_KEY）。表格自行複製列。 */
static HRESULT msg_table_put(LPTABLEDATA table, const SPropValue *props, ULONG count, ULONG index_tag, ULONG index, BOOL attachment)
{
    ULONG bytes;
    if (count > UINT32_MAX - 2 || !product(count + 2, sizeof(SPropValue), &bytes)) return MAPI_E_NOT_ENOUGH_MEMORY;
    SPropValue *row = HeapAlloc(GetProcessHeap(), 0, bytes);
    if (!row) return MAPI_E_NOT_ENOUGH_MEMORY;
    ULONG n = 0;
    for (ULONG i = 0; i < count; ++i) {
        const ULONG tag = props[i].ulPropTag, type = PROP_TYPE(tag);
        if (type == PT_OBJECT || type == PT_ERROR || PROP_ID(tag) == PROP_ID(index_tag)) continue;
        if (attachment && (PROP_ID(tag) == MSG_DATA_OBJ_ID || PROP_ID(tag) == PROP_ID(PR_INSTANCE_KEY))) continue;
        row[n++] = props[i];
    }
    row[n].ulPropTag = index_tag;
    row[n].dwAlignPad = 0;
    row[n++].Value.l = (LONG)index;
    BYTE key[4];
    msg_put32(key, index);
    if (attachment) {
        row[n].ulPropTag = PR_INSTANCE_KEY;
        row[n].dwAlignPad = 0;
        row[n].Value.bin.cb = sizeof(key);
        row[n++].Value.bin.lpb = key;
    }
    SRow r = {0, n, row};
    const HRESULT hr = table->lpVtbl->HrModifyRow(table, &r);
    HeapFree(GetProcessHeap(), 0, row);
    return hr;
}

static ULONG msg_table_rows(LPTABLEDATA data)
{
    TableData *d = table_data(data);
    EnterCriticalSection(&d->lock);
    const ULONG count = d->count;
    LeaveCriticalSection(&d->lock);
    return count;
}

/* 開一個 view；MAPI_UNICODE 時字串欄改成 PT_UNICODE */
static HRESULT msg_view(LPTABLEDATA data, BOOL unicode, LPFREEBUFFER release, LPMAPITABLE *out)
{
    *out = NULL;
    LPMAPITABLE view = NULL;
    HRESULT hr = data->lpVtbl->HrGetView(data, NULL, NULL, 0, &view);
    if (SUCCEEDED(hr) && unicode) {
        LPSPropTagArray columns = NULL;
        hr = view->lpVtbl->QueryColumns(view, 0, &columns);
        if (SUCCEEDED(hr)) {
            for (ULONG i = 0; i < columns->cValues; ++i) {
                const ULONG tag = columns->aulPropTag[i];
                if (prop_string_type(PROP_TYPE(tag))) columns->aulPropTag[i] = PROP_TAG(prop_string_as(PROP_TYPE(tag), TRUE), PROP_ID(tag));
            }
            hr = view->lpVtbl->SetColumns(view, columns, 0);
            release(columns);
        }
    }
    if (FAILED(hr)) {
        if (view) view->lpVtbl->Release(view);
        return hr;
    }
    *out = view;
    return S_OK;
}

/* 由子儲存體（收件者或附件）載入一列放入表格 */
static HRESULT msg_load_child(Msg *m, const WCHAR *prefix, ULONG id, LPTABLEDATA table, ULONG index_tag, BOOL attachment)
{
    WCHAR name[MSG_NAME];
    msg_named(name, prefix, id);
    IStorage *child = NULL;
    HRESULT hr = m->storage->lpVtbl->OpenStorage(m->storage, name, NULL, STGM_READ | STGM_SHARE_EXCLUSIVE, NULL, 0, &child);
    if (FAILED(hr)) return hr;
    PropData *temp = NULL;
    hr = msg_make_core(m, NULL, NULL, &temp);
    if (SUCCEEDED(hr)) hr = msg_load_props(child, temp, MSG_CHILD_HEADER, NULL, attachment ? MSG_DATA_OBJ_ID : 0);
    child->lpVtbl->Release(child);
    /* 以存放的標籤取值（不指定標籤時字串會依 flags 0 轉成 8 位元，表格與存檔都會失去 Unicode） */
    LPSPropTagArray tags = NULL;
    if (SUCCEEDED(hr)) {
        EnterCriticalSection(&temp->lock);
        tags = HeapAlloc(GetProcessHeap(), 0, CbNewSPropTagArray(temp->count ? temp->count : 1));
        if (tags) {
            tags->cValues = 0;
            for (ULONG i = 0; i < temp->count; ++i)
                if (temp->items[i].value && PROP_TYPE(temp->items[i].tag) != PT_OBJECT) tags->aulPropTag[tags->cValues++] = temp->items[i].tag;
        }
        LeaveCriticalSection(&temp->lock);
        if (!tags) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    }
    ULONG count = 0;
    LPSPropValue props = NULL;
    if (SUCCEEDED(hr) && tags->cValues) hr = prop_get(temp, tags, 0, &count, &props);
    if (SUCCEEDED(hr)) hr = msg_table_put(table, props, count, index_tag, id, attachment);
    HeapFree(GetProcessHeap(), 0, tags);
    if (props) m->release(props);
    if (temp) temp->iface.lpVtbl->Release(&temp->iface);
    return hr;
}

static HRESULT msg_load(Msg *m)
{
    const BOOL top = m->top == m;
    BYTE header[MSG_TOP_HEADER] = {0};
    HRESULT hr = msg_load_props(m->storage, m->core, top ? MSG_TOP_HEADER : MSG_EMBEDDED_HEADER, header, 0);
    if (FAILED(hr)) return hr;
    m->next_recipient = msg_get32(header + 8);
    m->next_attachment = msg_get32(header + 12);
    if (top) {
        EnterCriticalSection(&m->core->lock);
        hr = msg_load_names(m->storage, m->core);
        LeaveCriticalSection(&m->core->lock);
        if (FAILED(hr)) return hr;
    }
    if (top && (m->flags & MAPI_UNICODE)) { /* 依文件：以 MAPI_UNICODE 開啟的訊息在 PR_STORE_SUPPORT_MASK 顯示 STORE_UNICODE_OK */
        SPropValue mask = {PR_STORE_SUPPORT_MASK, 0, {.l = (LONG)MSG_STORE_UNICODE_OK}};
        EnterCriticalSection(&m->core->lock);
        const ULONG index = prop_find(m->core, PROP_ID(PR_STORE_SUPPORT_MASK));
        if (index < m->core->count && m->core->items[index].value && PROP_TYPE(m->core->items[index].tag) == PT_LONG)
            mask.Value.l |= m->core->items[index].value->Value.l;
        LeaveCriticalSection(&m->core->lock);
        hr = msg_core_put(m->core, &mask, PROPATTR_READABLE);
        if (FAILED(hr)) return hr;
    }
    MsgNumbers ids;
    hr = msg_list(m->storage, msg_recip_prefix, STGTY_STORAGE, &ids);
    for (ULONG i = 0; SUCCEEDED(hr) && i < ids.count; ++i) {
        hr = msg_load_child(m, msg_recip_prefix, ids.items[i], m->recipients, PR_ROWID, FALSE);
        if (ids.items[i] >= m->next_recipient) m->next_recipient = ids.items[i] == UINT32_MAX ? UINT32_MAX : ids.items[i] + 1;
    }
    HeapFree(GetProcessHeap(), 0, ids.items);
    if (FAILED(hr)) return hr;
    hr = msg_list(m->storage, msg_attach_prefix, STGTY_STORAGE, &ids);
    for (ULONG i = 0; SUCCEEDED(hr) && i < ids.count; ++i) {
        if (!prop_grow((void **)&m->records, &m->record_capacity, m->record_count + 1, sizeof(*m->records))) {
            hr = MAPI_E_NOT_ENOUGH_MEMORY;
            break;
        }
        m->records[m->record_count++] = (MsgRecord){.number = ids.items[i], .committed = TRUE};
        hr = msg_load_child(m, msg_attach_prefix, ids.items[i], m->attachments, PR_ATTACH_NUM, TRUE);
        if (ids.items[i] >= m->next_attachment) m->next_attachment = ids.items[i] == UINT32_MAX ? UINT32_MAX : ids.items[i] + 1;
    }
    HeapFree(GetProcessHeap(), 0, ids.items);
    if (FAILED(hr)) return hr;
    if (!m->writable) m->core->access = IPROP_READONLY;
    return S_OK;
}

static void msg_free(Msg *m)
{
    if (m->recipients) m->recipients->lpVtbl->Release(m->recipients);
    if (m->attachments) m->attachments->lpVtbl->Release(m->attachments);
    if (m->core) m->core->iface.lpVtbl->Release(&m->core->iface);
    for (ULONG i = 0; i < m->record_count; ++i)
        if (m->records[i].row) m->release(m->records[i].row);
    HeapFree(GetProcessHeap(), 0, m->records);
    if (m->storage) m->storage->lpVtbl->Release(m->storage);
    if (m->malloc) m->malloc->lpVtbl->Release(m->malloc);
    if (m->support) m->support->lpVtbl->Release(m->support);
    if (m->top == m) DeleteCriticalSection(&m->tree);
    HeapFree(GetProcessHeap(), 0, m);
}

/* 建立訊息物件並由 storage 載入。parent 為 NULL 時是頂層訊息；內嵌訊息須在樹鎖內呼叫 */
static HRESULT msg_open(IStorage *storage, MsgAttach *parent, LPALLOCATEBUFFER allocate, LPALLOCATEMORE more, LPFREEBUFFER release,
                        IMalloc *malloc, IUnknown *support, ULONG flags, BOOL writable, Msg **out)
{
    *out = NULL;
    Msg *m = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*m));
    if (!m) return MAPI_E_NOT_ENOUGH_MEMORY;
    m->iface.lpVtbl = &msg_vtable;
    m->references = 1;
    m->top = parent ? parent->message->top : m;
    if (!parent) InitializeCriticalSection(&m->tree);
    m->allocate = allocate;
    m->more = more;
    m->release = release;
    m->flags = flags;
    m->writable = writable;
    storage->lpVtbl->AddRef(storage);
    m->storage = storage;
    if (malloc) malloc->lpVtbl->AddRef(malloc);
    m->malloc = malloc;
    if (support) support->lpVtbl->AddRef(support);
    m->support = support;
    HRESULT hr = msg_make_core(m, parent ? prop_names_holder(parent->core) : NULL, "IMessage", &m->core);
    if (SUCCEEDED(hr))
        hr = CreateTable(NULL, allocate, more, release, NULL, TBLTYPE_DYNAMIC, PR_ROWID, (LPSPropTagArray)(void *)&msg_recipient_columns,
                         &m->recipients);
    if (SUCCEEDED(hr))
        hr = CreateTable(NULL, allocate, more, release, NULL, TBLTYPE_DYNAMIC, PR_ATTACH_NUM,
                         (LPSPropTagArray)(void *)&msg_attachment_columns, &m->attachments);
    if (SUCCEEDED(hr)) hr = msg_load(m);
    if (FAILED(hr)) {
        msg_free(m);
        return hr;
    }
    if (parent) {
        parent->iface.lpVtbl->AddRef(&parent->iface);
        m->parent = parent;
    }
    *out = m;
    return S_OK;
}

/* 呼叫時須持樹鎖。saving：訊息儲存，刪除、放棄與待加入的附件生效；否則為訊息釋放，只移除未隨訊息儲存的附件。
   表格異動會在同一執行緒同步送出通知，接收端可能重入本樹（開關附件、CreateAttach 使陣列重配置、再次 SaveChanges），
   所以第一階段以索引就地更新、每次外部呼叫後重新讀取紀錄；第二階段才壓實陣列，期間不呼叫任何會通知的介面。
   重入的 SaveChanges 由 msg_save 以 settling 旗標拒絕。 */
static HRESULT msg_settle(Msg *m, BOOL saving)
{
    HRESULT hr = S_OK;
    for (ULONG i = 0; saving && i < m->record_count; ++i) {
        if (m->records[i].deleted) {
            if (m->records[i].committed) {
                SPropValue index = {PR_ATTACH_NUM, 0, {.l = (LONG)m->records[i].number}};
                const HRESULT removed = m->attachments->lpVtbl->HrDeleteRow(m->attachments, &index);
                if (FAILED(removed) && removed != MAPI_E_NOT_FOUND) hr = removed;
                else m->records[i].committed = FALSE;
            }
            if (m->records[i].row) m->release(m->records[i].row);
            m->records[i].row = NULL;
            m->records[i].saved = FALSE;
        } else if (m->records[i].saved) {
            const LPSPropValue row = m->records[i].row; /* 表格先複製列才送通知 */
            const ULONG generation = m->records[i].generation;
            const HRESULT put = msg_table_put(m->attachments, row, m->records[i].row_count, PR_ATTACH_NUM, m->records[i].number, TRUE);
            if (FAILED(put)) {
                hr = put;
            } else {
                m->records[i].committed = TRUE;
                if (m->records[i].generation == generation) { /* 通知期間沒有再次儲存附件 */
                    if (m->records[i].row) m->release(m->records[i].row);
                    m->records[i].row = NULL;
                    m->records[i].saved = FALSE;
                }
            }
        }
    }
    ULONG kept = 0;
    for (ULONG i = 0; i < m->record_count; ++i) {
        const MsgRecord r = m->records[i];
        BOOL drop;
        if (!saving) drop = !r.committed;
        else if (r.saved) drop = FALSE;
        else drop = !r.open && !r.committed; /* 已刪除，或建立後沒有 SaveChanges 就關閉 */
        if (drop) {
            if (m->storage && m->writable) {
                WCHAR name[MSG_NAME];
                msg_named(name, msg_attach_prefix, r.number);
                m->storage->lpVtbl->DestroyElement(m->storage, name);
            }
            if (r.row) m->release(r.row);
            continue;
        }
        m->records[kept++] = r;
    }
    m->record_count = kept;
    return hr;
}

/* 呼叫時須持樹鎖 */
static HRESULT msg_save_recipients(Msg *m, ULONG *count)
{
    *count = 0;
    HRESULT hr = msg_purge(m->storage, msg_recip_prefix, STGTY_STORAGE);
    for (ULONG i = 0; SUCCEEDED(hr); ++i) {
        LPSRow row = NULL;
        hr = m->recipients->lpVtbl->HrEnumRow(m->recipients, i, &row);
        if (FAILED(hr) || !row) break;
        const SPropValue *id = NULL;
        for (ULONG k = 0; k < row->cValues && !id; ++k)
            if (row->lpProps[k].ulPropTag == PR_ROWID) id = &row->lpProps[k];
        if (id) {
            WCHAR name[MSG_NAME];
            msg_named(name, msg_recip_prefix, (ULONG)id->Value.l);
            IStorage *child = NULL;
            hr = m->storage->lpVtbl->CreateStorage(m->storage, name, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &child);
            if (SUCCEEDED(hr)) {
                static const BYTE header[MSG_CHILD_HEADER] = {0};
                hr = msg_put_props(child, row->lpProps, NULL, row->cValues, header, MSG_CHILD_HEADER, 0);
                if (SUCCEEDED(hr)) hr = child->lpVtbl->Commit(child, STGC_DEFAULT);
                child->lpVtbl->Release(child);
            }
            if (SUCCEEDED(hr)) ++*count;
        }
        m->release(row);
    }
    return hr;
}

/* 呼叫時須持樹鎖 */
static HRESULT msg_save(Msg *m, ULONG flags)
{
    const BOOL top = m->top == m;
    if (msg_closed(m)) return MAPI_E_INVALID_OBJECT;
    if (!m->writable || !m->storage) return MAPI_E_NO_ACCESS;
    if (m->settling) return MAPI_E_BUSY;
    ULONG recipients = 0, attachments = 0;
    HRESULT hr = msg_save_recipients(m, &recipients);
    m->settling = TRUE;
    if (SUCCEEDED(hr)) hr = msg_settle(m, TRUE);
    m->settling = FALSE;
    for (ULONG i = 0; i < m->record_count; ++i) attachments += m->records[i].committed;
    if (SUCCEEDED(hr) && top) {
        EnterCriticalSection(&m->core->lock);
        hr = msg_save_names(m->storage, m->core);
        LeaveCriticalSection(&m->core->lock);
    }
    if (SUCCEEDED(hr)) {
        BYTE header[MSG_TOP_HEADER] = {0};
        msg_put32(header + 8, recipients ? m->next_recipient : 0); /* 沒有子儲存體時依 MS-OXMSG 必須為 0 */
        msg_put32(header + 12, attachments ? m->next_attachment : 0);
        msg_put32(header + 16, recipients);
        msg_put32(header + 20, attachments);
        hr = msg_save_core(m->storage, m->core, header, top ? MSG_TOP_HEADER : MSG_EMBEDDED_HEADER, 0);
    }
    if (SUCCEEDED(hr) && (!top || !(m->flags & IMSG_NO_ISTG_COMMIT))) hr = m->storage->lpVtbl->Commit(m->storage, STGC_DEFAULT);
    if (SUCCEEDED(hr)) hr = prop_save(&m->core->iface, flags);
    if (SUCCEEDED(hr) && (flags & KEEP_OPEN_READONLY)) m->writable = FALSE;
    return hr;
}

/* ---------- 附件 ---------- */

/* 呼叫時須持樹鎖：開啟附件子儲存體；create 時不存在就建立 */
static HRESULT msg_attach_storage(MsgAttach *a, BOOL create)
{
    if (a->storage) return S_OK;
    Msg *m = a->message;
    if (!m->storage) return MAPI_E_INVALID_OBJECT;
    WCHAR name[MSG_NAME];
    msg_named(name, msg_attach_prefix, a->number);
    HRESULT hr = m->storage->lpVtbl->OpenStorage(m->storage, name, NULL, (a->writable ? STGM_READWRITE : STGM_READ) | STGM_SHARE_EXCLUSIVE,
                                                 NULL, 0, &a->storage);
    if (hr == STG_E_FILENOTFOUND && create && a->writable)
        hr = m->storage->lpVtbl->CreateStorage(m->storage, name, STGM_FAILIFTHERE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, 0,
                                               &a->storage);
    if (FAILED(hr)) a->storage = NULL;
    return hr;
}

/* 呼叫時須持樹鎖：建立附件物件（load 時由子儲存體載入），PR_ATTACH_NUM 為唯讀 */
static HRESULT msg_attach_new(Msg *m, MsgRecord *r, BOOL writable, BOOL load, MsgAttach **out)
{
    *out = NULL;
    MsgAttach *a = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*a));
    if (!a) return MAPI_E_NOT_ENOUGH_MEMORY;
    a->iface.lpVtbl = &msg_attach_vtable;
    a->references = 1;
    a->message = m;
    a->number = r->number;
    a->writable = writable;
    HRESULT hr = msg_make_core(m, prop_names_holder(m->core), "IAttach", &a->core);
    if (SUCCEEDED(hr) && load) {
        hr = msg_attach_storage(a, FALSE);
        if (hr == STG_E_FILENOTFOUND) hr = S_OK; /* 建立後尚未儲存 */
        if (SUCCEEDED(hr) && a->storage) hr = msg_load_props(a->storage, a->core, MSG_CHILD_HEADER, NULL, 0);
    }
    if (SUCCEEDED(hr)) {
        const SPropValue number = {PR_ATTACH_NUM, 0, {.l = (LONG)r->number}};
        hr = msg_core_put(a->core, &number, PROPATTR_READABLE);
    }
    if (FAILED(hr)) {
        if (a->storage) a->storage->lpVtbl->Release(a->storage);
        if (a->core) a->core->iface.lpVtbl->Release(&a->core->iface);
        HeapFree(GetProcessHeap(), 0, a);
        return hr;
    }
    if (!writable) a->core->access = IPROP_READONLY;
    m->iface.lpVtbl->AddRef(&m->iface);
    r->open = a;
    *out = a;
    return S_OK;
}

static BOOL msg_attach_iid(REFIID iid) { return storage_iid(iid, 0) || storage_iid(iid, 0x00020303) || storage_iid(iid, 0x00020308); }

/* 讀取附件的 PR_ATTACH_METHOD 與是否有資料物件佔位 */
static void msg_attach_kind(MsgAttach *a, BOOL *object, ULONG *method)
{
    PropData *d = a->core;
    EnterCriticalSection(&d->lock);
    const ULONG index = prop_find(d, MSG_DATA_OBJ_ID), kind = prop_find(d, PROP_ID(PR_ATTACH_METHOD));
    *object = index < d->count && PROP_TYPE(d->items[index].tag) == PT_OBJECT;
    *method = kind < d->count && d->items[kind].value && PROP_TYPE(d->items[kind].tag) == PT_LONG ? (ULONG)d->items[kind].value->Value.l : 0;
    LeaveCriticalSection(&d->lock);
}

/* ---------- IMessage ---------- */

static HRESULT WINAPI msg_query(IMessage *iface, REFIID iid, void **out)
{
    if (!out) return MAPI_E_INVALID_PARAMETER;
    *out = NULL;
    if (!iid) return MAPI_E_INVALID_PARAMETER;
    if (!storage_iid(iid, 0) && !storage_iid(iid, 0x00020303) && !storage_iid(iid, 0x00020307)) return MAPI_E_INTERFACE_NOT_SUPPORTED;
    InterlockedIncrement(&msg_of(iface)->references);
    *out = iface;
    return S_OK;
}

static ULONG WINAPI msg_addref(IMessage *iface) { return (ULONG)InterlockedIncrement(&msg_of(iface)->references); }

static ULONG WINAPI msg_release(IMessage *iface)
{
    Msg *m = msg_of(iface), *top = m->top;
    if (m != top) { /* 內嵌訊息：在樹鎖內歸零並清除附件的弱參考 */
        EnterCriticalSection(&top->tree);
        const LONG left = InterlockedDecrement(&m->references);
        if (!left) {
            if (m->parent->embedded == m) m->parent->embedded = NULL;
            msg_settle(m, FALSE);
            if (m->storage) {
                m->storage->lpVtbl->Release(m->storage);
                m->storage = NULL;
            }
        }
        LeaveCriticalSection(&top->tree);
        if (left) return (ULONG)left;
        MsgAttach *parent = m->parent;
        msg_free(m);
        parent->iface.lpVtbl->Release(&parent->iface);
        return 0;
    }
    const LONG left = InterlockedDecrement(&m->references);
    if (left) return (ULONG)left;
    AcquireSRWLockExclusive(&msg_sessions);
    if (m->session) {
        for (Msg **link = &m->session->first; *link; link = &(*link)->next_in_session)
            if (*link == m) {
                *link = m->next_in_session;
                break;
            }
        m->session = NULL;
    }
    ReleaseSRWLockExclusive(&msg_sessions);
    EnterCriticalSection(&m->tree);
    msg_settle(m, FALSE);
    if (m->storage) {
        m->storage->lpVtbl->Release(m->storage);
        m->storage = NULL;
    }
    LeaveCriticalSection(&m->tree);
    if (m->callback) m->callback(m->caller_data, &m->iface);
    msg_free(m);
    return 0;
}

static HRESULT WINAPI msg_last_error(IMessage *iface, HRESULT code, ULONG flags, LPMAPIERROR *out)
{
    return prop_last_error(&msg_of(iface)->core->iface, code, flags, out);
}

static HRESULT msg_save_flags(ULONG flags)
{
    if (flags & ~(KEEP_OPEN_READONLY | KEEP_OPEN_READWRITE | FORCE_SAVE | MAPI_DEFERRED_ERRORS)) return MAPI_E_UNKNOWN_FLAGS;
    if ((flags & KEEP_OPEN_READONLY) && (flags & KEEP_OPEN_READWRITE)) return MAPI_E_INVALID_PARAMETER;
    return S_OK;
}

static HRESULT WINAPI msg_save_changes(IMessage *iface, ULONG flags)
{
    Msg *m = msg_of(iface);
    HRESULT hr = msg_save_flags(flags);
    if (SUCCEEDED(hr)) {
        EnterCriticalSection(msg_lock(m));
        hr = msg_save(m, flags);
        LeaveCriticalSection(msg_lock(m));
    }
    return msg_result(m->core, "SaveChanges", hr);
}

#define MSG_ALIVE(m, method)                                                                       \
    do {                                                                                           \
        if (msg_closed(m)) return prop_result((m)->core, method, MAPI_E_INVALID_OBJECT);           \
    } while (0)

static HRESULT WINAPI msg_get_props(IMessage *iface, LPSPropTagArray tags, ULONG flags, ULONG *count, LPSPropValue *out)
{
    Msg *m = msg_of(iface);
    MSG_ALIVE(m, "GetProps");
    return prop_get_props(&m->core->iface, tags, flags, count, out);
}

static HRESULT WINAPI msg_get_list(IMessage *iface, ULONG flags, LPSPropTagArray *out)
{
    Msg *m = msg_of(iface);
    MSG_ALIVE(m, "GetPropList");
    return prop_get_list(&m->core->iface, flags, out);
}

static HRESULT WINAPI msg_open_property(IMessage *iface, ULONG tag, LPCIID iid, ULONG options, ULONG flags, LPUNKNOWN *out)
{
    Msg *m = msg_of(iface);
    if (!out) return prop_result(m->core, "OpenProperty", MAPI_E_INVALID_PARAMETER);
    *out = NULL;
    MSG_ALIVE(m, "OpenProperty");
    if (tag != PR_MESSAGE_RECIPIENTS && tag != PR_MESSAGE_ATTACHMENTS) return prop_open_property(&m->core->iface, tag, iid, options, flags, out);
    if (!iid || IsBadReadPtr(iid, sizeof(IID))) return prop_result(m->core, "OpenProperty", MAPI_E_INVALID_PARAMETER);
    if (flags & ~(MAPI_MODIFY | MAPI_CREATE | MAPI_DEFERRED_ERRORS)) return prop_result(m->core, "OpenProperty", MAPI_E_UNKNOWN_FLAGS);
    if (!storage_iid(iid, 0x00020301)) return prop_result(m->core, "OpenProperty", MAPI_E_INTERFACE_NOT_SUPPORTED);
    if (flags & MAPI_CREATE) return prop_result(m->core, "OpenProperty", MAPI_E_NO_ACCESS); /* 表格只能讀取 */
    return prop_result(m->core, "OpenProperty", msg_view(tag == PR_MESSAGE_RECIPIENTS ? m->recipients : m->attachments,
                                                        (m->flags & MAPI_UNICODE) != 0, m->release, (LPMAPITABLE *)out));
}

static HRESULT WINAPI msg_set_props(IMessage *iface, ULONG count, LPSPropValue props, LPSPropProblemArray *problems)
{
    Msg *m = msg_of(iface);
    MSG_ALIVE(m, "SetProps");
    return prop_set_props(&m->core->iface, count, props, problems);
}

static HRESULT WINAPI msg_delete_props(IMessage *iface, LPSPropTagArray tags, LPSPropProblemArray *problems)
{
    Msg *m = msg_of(iface);
    MSG_ALIVE(m, "DeleteProps");
    return prop_delete_props(&m->core->iface, tags, problems);
}

static HRESULT WINAPI msg_names_from_ids(IMessage *iface, LPSPropTagArray *tags, LPGUID set, ULONG flags, ULONG *count, LPMAPINAMEID **out)
{
    Msg *m = msg_of(iface);
    MSG_ALIVE(m, "GetNamesFromIDs");
    return prop_names_from_ids(&m->core->iface, tags, set, flags, count, out);
}

static HRESULT WINAPI msg_ids_from_names(IMessage *iface, ULONG count, LPMAPINAMEID *names, ULONG flags, LPSPropTagArray *out)
{
    Msg *m = msg_of(iface);
    MSG_ALIVE(m, "GetIDsFromNames");
    return prop_ids_from_names(&m->core->iface, count, names, flags, out);
}

static HRESULT WINAPI msg_attachment_table(IMessage *iface, ULONG flags, LPMAPITABLE *out)
{
    Msg *m = msg_of(iface);
    if (!out) return prop_result(m->core, "GetAttachmentTable", MAPI_E_INVALID_PARAMETER);
    *out = NULL;
    if (flags & ~(MAPI_UNICODE | MAPI_DEFERRED_ERRORS)) return prop_result(m->core, "GetAttachmentTable", MAPI_E_UNKNOWN_FLAGS);
    MSG_ALIVE(m, "GetAttachmentTable");
    return prop_result(m->core, "GetAttachmentTable", msg_view(m->attachments, (flags & MAPI_UNICODE) != 0, m->release, out));
}

static HRESULT WINAPI msg_recipient_table(IMessage *iface, ULONG flags, LPMAPITABLE *out)
{
    Msg *m = msg_of(iface);
    if (!out) return prop_result(m->core, "GetRecipientTable", MAPI_E_INVALID_PARAMETER);
    *out = NULL;
    if (flags & ~(MAPI_UNICODE | MAPI_DEFERRED_ERRORS)) return prop_result(m->core, "GetRecipientTable", MAPI_E_UNKNOWN_FLAGS);
    MSG_ALIVE(m, "GetRecipientTable");
    return prop_result(m->core, "GetRecipientTable", msg_view(m->recipients, (flags & MAPI_UNICODE) != 0, m->release, out));
}

static HRESULT WINAPI msg_open_attach(IMessage *iface, ULONG number, LPCIID iid, ULONG flags, LPATTACH *out)
{
    Msg *m = msg_of(iface);
    if (!out) return prop_result(m->core, "OpenAttach", MAPI_E_INVALID_PARAMETER);
    *out = NULL;
    if (flags & ~(MAPI_BEST_ACCESS | MAPI_DEFERRED_ERRORS | MAPI_MODIFY)) return prop_result(m->core, "OpenAttach", MAPI_E_UNKNOWN_FLAGS);
    if (iid && (IsBadReadPtr(iid, sizeof(IID)) || !msg_attach_iid(iid))) return prop_result(m->core, "OpenAttach", MAPI_E_INTERFACE_NOT_SUPPORTED);
    EnterCriticalSection(msg_lock(m));
    HRESULT hr = msg_closed(m) ? MAPI_E_INVALID_OBJECT : S_OK;
    MsgRecord *r = SUCCEEDED(hr) ? msg_record(m, number) : NULL;
    if (SUCCEEDED(hr) && (!r || r->deleted)) hr = MAPI_E_NOT_FOUND;
    if (SUCCEEDED(hr) && (flags & MAPI_MODIFY) && !(flags & MAPI_BEST_ACCESS) && !m->writable) hr = MAPI_E_NO_ACCESS;
    MsgAttach *a = NULL;
    if (SUCCEEDED(hr) && r->open) {
        a = r->open; /* 再次開啟傳回同一物件（歸零只在樹鎖內發生，這裡仍有參考） */
        InterlockedIncrement(&a->references);
    } else if (SUCCEEDED(hr)) {
        hr = msg_attach_new(m, r, m->writable && (flags & (MAPI_MODIFY | MAPI_BEST_ACCESS)), TRUE, &a);
    }
    LeaveCriticalSection(msg_lock(m));
    if (FAILED(hr)) return msg_result(m->core, "OpenAttach", hr);
    *out = &a->iface;
    return S_OK;
}

static HRESULT WINAPI msg_create_attach(IMessage *iface, LPCIID iid, ULONG flags, ULONG *number, LPATTACH *out)
{
    Msg *m = msg_of(iface);
    if (!number || !out) return prop_result(m->core, "CreateAttach", MAPI_E_INVALID_PARAMETER);
    *out = NULL;
    if (flags & ~MAPI_DEFERRED_ERRORS) return prop_result(m->core, "CreateAttach", MAPI_E_UNKNOWN_FLAGS);
    if (iid && (IsBadReadPtr(iid, sizeof(IID)) || !msg_attach_iid(iid))) return prop_result(m->core, "CreateAttach", MAPI_E_INTERFACE_NOT_SUPPORTED);
    EnterCriticalSection(msg_lock(m));
    HRESULT hr = msg_closed(m) ? MAPI_E_INVALID_OBJECT : !m->writable ? MAPI_E_NO_ACCESS : S_OK;
    ULONG live = 0;
    for (ULONG i = 0; i < m->record_count; ++i) live += !m->records[i].deleted;
    if (SUCCEEDED(hr) && live >= MSG_CHILD_LIMIT) hr = MAPI_E_TOO_BIG;
    ULONG id = m->next_attachment;
    while (SUCCEEDED(hr) && msg_record(m, id)) {
        if (id == UINT32_MAX) hr = MAPI_E_TOO_BIG;
        else ++id;
    }
    if (SUCCEEDED(hr) && id == UINT32_MAX) hr = MAPI_E_TOO_BIG;
    if (SUCCEEDED(hr) && !prop_grow((void **)&m->records, &m->record_capacity, m->record_count + 1, sizeof(*m->records)))
        hr = MAPI_E_NOT_ENOUGH_MEMORY;
    MsgAttach *a = NULL;
    if (SUCCEEDED(hr)) {
        m->records[m->record_count] = (MsgRecord){.number = id};
        hr = msg_attach_new(m, &m->records[m->record_count], TRUE, FALSE, &a);
        if (SUCCEEDED(hr)) {
            ++m->record_count;
            m->next_attachment = id + 1;
        }
    }
    LeaveCriticalSection(msg_lock(m));
    if (FAILED(hr)) return msg_result(m->core, "CreateAttach", hr);
    *number = id;
    *out = &a->iface;
    return S_OK;
}

static HRESULT WINAPI msg_delete_attach(IMessage *iface, ULONG number, ULONG ui, LPMAPIPROGRESS progress, ULONG flags)
{
    Msg *m = msg_of(iface);
    (void)ui;
    (void)progress;
    if (flags & ~ATTACH_DIALOG) return prop_result(m->core, "DeleteAttach", MAPI_E_UNKNOWN_FLAGS);
    EnterCriticalSection(msg_lock(m));
    HRESULT hr = msg_closed(m) ? MAPI_E_INVALID_OBJECT : !m->writable ? MAPI_E_NO_ACCESS : S_OK;
    MsgRecord *r = SUCCEEDED(hr) ? msg_record(m, number) : NULL;
    if (SUCCEEDED(hr) && (!r || r->deleted)) hr = MAPI_E_NOT_FOUND;
    if (SUCCEEDED(hr)) r->deleted = TRUE;
    LeaveCriticalSection(msg_lock(m));
    return prop_result(m->core, "DeleteAttach", hr);
}

static const SPropValue *msg_find_tag(const SPropValue *props, ULONG count, ULONG tag)
{
    for (ULONG i = 0; i < count; ++i)
        if (props[i].ulPropTag == tag) return &props[i];
    return NULL;
}

static HRESULT WINAPI msg_modify_recipients(IMessage *iface, ULONG flags, LPADRLIST mods)
{
    Msg *m = msg_of(iface);
    if (flags & ~(MODRECIP_ADD | MODRECIP_MODIFY | MODRECIP_REMOVE)) return prop_result(m->core, "ModifyRecipients", MAPI_E_UNKNOWN_FLAGS);
    if (flags & (flags - 1)) return prop_result(m->core, "ModifyRecipients", MAPI_E_INVALID_PARAMETER); /* 一次只能一種操作 */
    if (!mods || IsBadReadPtr(mods, offsetof(ADRLIST, aEntries)) || mods->cEntries > (UINT32_MAX - offsetof(ADRLIST, aEntries)) / sizeof(ADRENTRY) ||
        IsBadReadPtr(mods, (UINT)(offsetof(ADRLIST, aEntries) + mods->cEntries * sizeof(ADRENTRY))))
        return prop_result(m->core, "ModifyRecipients", MAPI_E_INVALID_PARAMETER);
    ULONG adding = 0;
    for (ULONG i = 0; i < mods->cEntries; ++i) {
        ADRENTRY *e = &mods->aEntries[i];
        if (!e->cValues) continue; /* NULL 收件者 */
        if (!e->rgPropVals || FBadRow((LPSRow)(void *)e)) return prop_result(m->core, "ModifyRecipients", MAPI_E_INVALID_PARAMETER);
        for (ULONG k = 0; k < e->cValues; ++k)
            if (PROP_TYPE(e->rgPropVals[k].ulPropTag) == PT_NULL) return prop_result(m->core, "ModifyRecipients", MAPI_E_INVALID_PARAMETER);
        if ((flags & (MODRECIP_MODIFY | MODRECIP_REMOVE)) && !msg_find_tag(e->rgPropVals, e->cValues, PR_ROWID))
            return prop_result(m->core, "ModifyRecipients", MAPI_E_INVALID_PARAMETER);
        ++adding;
    }
    EnterCriticalSection(msg_lock(m));
    HRESULT hr = msg_closed(m) ? MAPI_E_INVALID_OBJECT : !m->writable ? MAPI_E_NO_ACCESS : S_OK;
    /* 先核對：要修改或移除的列必須存在；新增後不可超過上限 */
    for (ULONG i = 0; SUCCEEDED(hr) && (flags & (MODRECIP_MODIFY | MODRECIP_REMOVE)) && i < mods->cEntries; ++i) {
        const ADRENTRY *e = &mods->aEntries[i];
        if (!e->cValues) continue;
        LPSRow found = NULL;
        hr = m->recipients->lpVtbl->HrQueryRow(m->recipients, (LPSPropValue)msg_find_tag(e->rgPropVals, e->cValues, PR_ROWID), &found, NULL);
        if (found) m->release(found);
    }
    const ULONG existing = flags ? msg_table_rows(m->recipients) : 0;
    if (SUCCEEDED(hr) && !(flags & (MODRECIP_MODIFY | MODRECIP_REMOVE)) && adding > MSG_CHILD_LIMIT - (existing < MSG_CHILD_LIMIT ? existing : MSG_CHILD_LIMIT))
        hr = MAPI_E_TOO_BIG;
    if (SUCCEEDED(hr) && !(flags & (MODRECIP_MODIFY | MODRECIP_REMOVE)) && adding > UINT32_MAX - m->next_recipient) hr = MAPI_E_TOO_BIG;
    if (SUCCEEDED(hr) && !flags) hr = m->recipients->lpVtbl->HrDeleteRows(m->recipients, TAD_ALL_ROWS, NULL, NULL);
    for (ULONG i = 0; SUCCEEDED(hr) && i < mods->cEntries; ++i) {
        const ADRENTRY *e = &mods->aEntries[i];
        if (!e->cValues) continue;
        const SPropValue *rowid = msg_find_tag(e->rgPropVals, e->cValues, PR_ROWID);
        if (flags & MODRECIP_REMOVE) {
            hr = m->recipients->lpVtbl->HrDeleteRow(m->recipients, (LPSPropValue)rowid);
        } else if (flags & MODRECIP_MODIFY) { /* 整列取代 */
            hr = msg_table_put(m->recipients, e->rgPropVals, e->cValues, PR_ROWID, (ULONG)rowid->Value.l, FALSE);
        } else {
            hr = msg_table_put(m->recipients, e->rgPropVals, e->cValues, PR_ROWID, m->next_recipient, FALSE);
            if (SUCCEEDED(hr)) ++m->next_recipient;
        }
    }
    LeaveCriticalSection(msg_lock(m));
    return prop_result(m->core, "ModifyRecipients", SUCCEEDED(hr) ? S_OK : hr);
}

static HRESULT WINAPI msg_submit(IMessage *iface, ULONG flags)
{
    Msg *m = msg_of(iface);
    if (flags & ~FORCE_SUBMIT) return prop_result(m->core, "SubmitMessage", MAPI_E_UNKNOWN_FLAGS);
    MSG_ALIVE(m, "SubmitMessage");
    return prop_result(m->core, "SubmitMessage", MAPI_E_NO_SUPPORT); /* 不在訊息存放區中，沒有傳輸 */
}

/* 呼叫時須持 core 鎖：不論屬性的唯讀位元直接寫入（SetReadFlag 維護的旗標） */
static HRESULT msg_force_put(PropData *d, const SPropValue *v)
{
    LPSPropValue stored = NULL;
    SCODE sc = prop_store_value(d, v, &stored);
    if (SUCCEEDED(sc)) {
        sc = prop_put(d, stored);
        if (FAILED(sc)) d->release(stored);
    }
    return sc;
}

static HRESULT WINAPI msg_set_read_flag(IMessage *iface, ULONG flags)
{
    Msg *m = msg_of(iface);
    const ULONG known = SUPPRESS_RECEIPT | CLEAR_READ_FLAG | MAPI_DEFERRED_ERRORS | GENERATE_RECEIPT_ONLY | CLEAR_RN_PENDING | CLEAR_NRN_PENDING;
    if (flags & ~known) return prop_result(m->core, "SetReadFlag", MAPI_E_UNKNOWN_FLAGS);
    if ((flags & (SUPPRESS_RECEIPT | CLEAR_READ_FLAG)) == (SUPPRESS_RECEIPT | CLEAR_READ_FLAG) ||
        (flags & (CLEAR_READ_FLAG | GENERATE_RECEIPT_ONLY)) == (CLEAR_READ_FLAG | GENERATE_RECEIPT_ONLY))
        return prop_result(m->core, "SetReadFlag", MAPI_E_INVALID_PARAMETER);
    MSG_ALIVE(m, "SetReadFlag");
    PropData *d = m->core;
    EnterCriticalSection(&d->lock);
    HRESULT hr = d->access == IPROP_READONLY ? MAPI_E_NO_ACCESS : S_OK;
    if (SUCCEEDED(hr)) {
        const ULONG index = prop_find(d, PROP_ID(PR_MESSAGE_FLAGS));
        const BOOL present = index < d->count && d->items[index].value && PROP_TYPE(d->items[index].tag) == PT_LONG;
        const ULONG before = present ? (ULONG)d->items[index].value->Value.l : 0;
        ULONG value = before;
        if (flags & CLEAR_READ_FLAG) value &= ~MSGFLAG_READ;
        else if (!(flags & GENERATE_RECEIPT_ONLY)) value |= MSGFLAG_READ;
        if (flags & CLEAR_RN_PENDING) value &= ~MSGFLAG_RN_PENDING;
        if (flags & CLEAR_NRN_PENDING) value &= ~MSGFLAG_NRN_PENDING;
        if (!present || value != before) {
            const SPropValue v = {PR_MESSAGE_FLAGS, 0, {.l = (LONG)value}};
            hr = msg_force_put(d, &v);
        }
        if (SUCCEEDED(hr) && (flags & (SUPPRESS_RECEIPT | GENERATE_RECEIPT_ONLY)) == (SUPPRESS_RECEIPT | GENERATE_RECEIPT_ONLY)) {
            const ULONG receipt = prop_find(d, PROP_ID(PR_READ_RECEIPT_REQUESTED));
            if (receipt < d->count && d->items[receipt].value && d->items[receipt].value->Value.b) {
                const SPropValue v = {PR_READ_RECEIPT_REQUESTED, 0, {.b = 0}};
                hr = msg_force_put(d, &v);
            }
        }
    }
    LeaveCriticalSection(&d->lock);
    return prop_result(d, "SetReadFlag", hr);
}

/* ---------- 複製 ---------- */

/* 移除問題陣列中指定 ID 的 MAPI_E_NOT_FOUND（子物件另外複製）；清空時釋放 */
static void msg_strip_problems(LPFREEBUFFER release, LPSPropProblemArray *problems, ULONG first, ULONG second)
{
    if (!problems || !*problems) return;
    LPSPropProblemArray p = *problems;
    ULONG kept = 0;
    for (ULONG i = 0; i < p->cProblem; ++i) {
        const ULONG id = PROP_ID(p->aProblem[i].ulPropTag);
        if ((id == first || id == second) && p->aProblem[i].scode == MAPI_E_NOT_FOUND) continue;
        p->aProblem[kept++] = p->aProblem[i];
    }
    p->cProblem = kept;
    if (!kept) {
        release(p);
        *problems = NULL;
    }
}

/* 目的物件的表格是否已有列（MAPI_NOREPLACE） */
static BOOL msg_target_has_rows(LPMESSAGE target, BOOL attachments)
{
    LPMAPITABLE table = NULL;
    const HRESULT hr = attachments ? target->lpVtbl->GetAttachmentTable(target, 0, &table) : target->lpVtbl->GetRecipientTable(target, 0, &table);
    if (FAILED(hr) || !table) return FALSE;
    ULONG count = 0;
    if (FAILED(table->lpVtbl->GetRowCount(table, 0, &count))) count = 0;
    table->lpVtbl->Release(table);
    return count != 0;
}

static HRESULT msg_copy_recipients(Msg *m, LPMESSAGE target, ULONG flags)
{
    if ((flags & MAPI_NOREPLACE) && msg_target_has_rows(target, FALSE)) return S_OK;
    const ULONG count = msg_table_rows(m->recipients);
    LPADRLIST list = NULL;
    HRESULT hr = MAPIAllocateBuffer(CbNewADRLIST(count), (void **)&list);
    if (SUCCEEDED(hr) && !list) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    if (FAILED(hr)) return hr;
    list->cEntries = 0;
    for (ULONG i = 0; SUCCEEDED(hr) && i < count; ++i) {
        LPSRow row = NULL;
        hr = m->recipients->lpVtbl->HrEnumRow(m->recipients, i, &row);
        if (FAILED(hr) || !row) break;
        ADRENTRY *e = &list->aEntries[list->cEntries];
        e->ulReserved1 = 0;
        e->cValues = 0;
        e->rgPropVals = NULL;
        hr = MAPIAllocateBuffer((ULONG)(row->cValues ? row->cValues : 1) * (ULONG)sizeof(SPropValue), (void **)&e->rgPropVals);
        if (SUCCEEDED(hr) && !e->rgPropVals) hr = MAPI_E_NOT_ENOUGH_MEMORY;
        if (SUCCEEDED(hr)) ++list->cEntries;
        for (ULONG k = 0; SUCCEEDED(hr) && k < row->cValues; ++k) {
            if (row->lpProps[k].ulPropTag == PR_ROWID) continue; /* 由目的訊息配發 */
            hr = PropCopyMore(&e->rgPropVals[e->cValues], &row->lpProps[k], MAPIAllocateMore, e->rgPropVals);
            if (SUCCEEDED(hr)) ++e->cValues;
        }
        m->release(row);
        /* 具名屬性換成目的訊息的 ID；無法對應者不複製 */
        PropProblems ignored = {0};
        if (SUCCEEDED(hr) && e->cValues) hr = prop_copy_names(m->core, (LPMAPIPROP)target, e->rgPropVals, e->cValues, &ignored);
        HeapFree(GetProcessHeap(), 0, ignored.items);
        ULONG kept = 0;
        for (ULONG k = 0; SUCCEEDED(hr) && k < e->cValues; ++k)
            if (PROP_TYPE(e->rgPropVals[k].ulPropTag) != PT_ERROR) e->rgPropVals[kept++] = e->rgPropVals[k];
        if (SUCCEEDED(hr)) e->cValues = kept;
    }
    if (SUCCEEDED(hr)) hr = target->lpVtbl->ModifyRecipients(target, 0, list);
    for (ULONG i = 0; i < list->cEntries; ++i) MAPIFreeBuffer(list->aEntries[i].rgPropVals);
    MAPIFreeBuffer(list);
    if (SUCCEEDED(hr) && (flags & MAPI_MOVE)) {
        EnterCriticalSection(msg_lock(m));
        hr = m->writable ? m->recipients->lpVtbl->HrDeleteRows(m->recipients, TAD_ALL_ROWS, NULL, NULL) : MAPI_E_NO_ACCESS;
        LeaveCriticalSection(msg_lock(m));
    }
    return hr;
}

static HRESULT msg_attach_copy(MsgAttach *a, const SPropTagArray *include, const SPropTagArray *exclude, BOOL data,
                               LPMAPIPROGRESS progress, LPCIID iface_id, LPVOID destination, ULONG flags, LPSPropProblemArray *problems);

static HRESULT msg_copy_attachments(Msg *m, LPMESSAGE target, ULONG flags)
{
    if ((flags & MAPI_NOREPLACE) && msg_target_has_rows(target, TRUE)) return S_OK;
    EnterCriticalSection(msg_lock(m));
    ULONG *numbers = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)(m->record_count ? m->record_count : 1) * sizeof(ULONG));
    ULONG count = 0;
    for (ULONG i = 0; numbers && i < m->record_count; ++i)
        if (m->records[i].committed && !m->records[i].deleted) numbers[count++] = m->records[i].number;
    LeaveCriticalSection(msg_lock(m));
    if (!numbers) return MAPI_E_NOT_ENOUGH_MEMORY;
    HRESULT hr = S_OK;
    for (ULONG i = 0; SUCCEEDED(hr) && i < count; ++i) {
        LPATTACH ours = NULL, theirs = NULL;
        hr = msg_open_attach(&m->iface, numbers[i], NULL, 0, &ours);
        if (hr == MAPI_E_NOT_FOUND) { /* 期間被刪除 */
            hr = S_OK;
            continue;
        }
        ULONG number = 0;
        if (SUCCEEDED(hr)) hr = target->lpVtbl->CreateAttach(target, NULL, 0, &number, &theirs);
        if (SUCCEEDED(hr))
            hr = msg_attach_copy(msg_attach_of(ours), NULL, NULL, TRUE, NULL, &msg_iid_prop, theirs, flags & ~(MAPI_MOVE | MAPI_DIALOG), NULL);
        if (SUCCEEDED(hr)) hr = theirs->lpVtbl->SaveChanges(theirs, 0);
        if (theirs) theirs->lpVtbl->Release(theirs);
        if (ours) ours->lpVtbl->Release(ours);
        if (SUCCEEDED(hr) && (flags & MAPI_MOVE)) hr = msg_delete_attach(&m->iface, numbers[i], 0, NULL, 0);
    }
    HeapFree(GetProcessHeap(), 0, numbers);
    return SUCCEEDED(hr) ? S_OK : hr;
}

/* 目的物件支援 IMessage 時複製收件者與附件 */
static HRESULT msg_copy_children(Msg *m, LPVOID destination, ULONG flags, BOOL recipients, BOOL attachments)
{
    if (!recipients && !attachments) return S_OK;
    IUnknown *unknown = destination;
    LPMESSAGE target = NULL;
    if (FAILED(unknown->lpVtbl->QueryInterface(unknown, &msg_iid_message, (void **)&target)) || !target) return S_OK;
    HRESULT hr = recipients ? msg_copy_recipients(m, target, flags) : S_OK;
    if (SUCCEEDED(hr) && attachments) hr = msg_copy_attachments(m, target, flags);
    target->lpVtbl->Release(target);
    return hr;
}

/* CopyTo／CopyProps 共用的排除介面檢查：排除 IUnknown 或 IMAPIProp 即排除全部；排除本物件介面時不複製子物件 */
static HRESULT msg_excluded(ULONG count, LPCIID excluded, DWORD own, BOOL *children)
{
    ULONG bytes;
    if (count && (!excluded || !product(count, sizeof(IID), &bytes) || IsBadReadPtr(excluded, bytes))) return MAPI_E_INVALID_PARAMETER;
    *children = TRUE;
    for (ULONG i = 0; i < count; ++i) {
        if (storage_iid(&excluded[i], 0) || storage_iid(&excluded[i], 0x00020303)) return MAPI_E_INTERFACE_NOT_SUPPORTED;
        if (storage_iid(&excluded[i], own)) *children = FALSE;
    }
    return S_OK;
}

static HRESULT WINAPI msg_copy_to(IMessage *iface, ULONG excluded_count, LPCIID excluded, LPSPropTagArray exclude, ULONG ui,
                                  LPMAPIPROGRESS progress, LPCIID iface_id, LPVOID destination, ULONG flags, LPSPropProblemArray *problems)
{
    Msg *m = msg_of(iface);
    (void)ui;
    if (problems) *problems = NULL;
    BOOL children = TRUE;
    HRESULT hr = msg_excluded(excluded_count, excluded, 0x00020307, &children);
    if (SUCCEEDED(hr) && exclude && (prop_bad_tags(exclude) || !exclude->cValues)) hr = MAPI_E_INVALID_PARAMETER;
    if (SUCCEEDED(hr)) hr = prop_copy_arguments(iface_id, destination, flags);
    if (SUCCEEDED(hr) && msg_closed(m)) hr = MAPI_E_INVALID_OBJECT;
    if (SUCCEEDED(hr) && destination == (LPVOID)iface) hr = MAPI_E_NO_ACCESS;
    if (FAILED(hr)) return prop_result(m->core, "CopyTo", hr);
    hr = prop_copy(m->core, NULL, exclude, progress, iface_id, destination, flags, problems);
    if (SUCCEEDED(hr) && children) {
        const HRESULT copied = msg_copy_children(m, destination, flags, !prop_listed(exclude, PROP_ID(PR_MESSAGE_RECIPIENTS)),
                                                 !prop_listed(exclude, PROP_ID(PR_MESSAGE_ATTACHMENTS)));
        if (FAILED(copied)) {
            hr = copied;
            if (problems && *problems) {
                m->release(*problems);
                *problems = NULL;
            }
        }
    }
    return msg_result(m->core, "CopyTo", hr);
}

static HRESULT WINAPI msg_copy_props(IMessage *iface, LPSPropTagArray include, ULONG ui, LPMAPIPROGRESS progress, LPCIID iface_id,
                                     LPVOID destination, ULONG flags, LPSPropProblemArray *problems)
{
    Msg *m = msg_of(iface);
    (void)ui;
    if (problems) *problems = NULL;
    HRESULT hr = prop_bad_tags(include) ? MAPI_E_INVALID_PARAMETER : prop_copy_arguments(iface_id, destination, flags);
    if (SUCCEEDED(hr) && msg_closed(m)) hr = MAPI_E_INVALID_OBJECT;
    if (SUCCEEDED(hr) && destination == (LPVOID)iface) hr = MAPI_E_NO_ACCESS;
    if (FAILED(hr)) return prop_result(m->core, "CopyProps", hr);
    hr = prop_copy(m->core, include, NULL, progress, iface_id, destination, flags, problems);
    msg_strip_problems(m->release, problems, PROP_ID(PR_MESSAGE_RECIPIENTS), PROP_ID(PR_MESSAGE_ATTACHMENTS));
    if (SUCCEEDED(hr)) {
        const HRESULT copied = msg_copy_children(m, destination, flags, prop_listed(include, PROP_ID(PR_MESSAGE_RECIPIENTS)),
                                                 prop_listed(include, PROP_ID(PR_MESSAGE_ATTACHMENTS)));
        if (FAILED(copied)) {
            hr = copied;
            if (problems && *problems) {
                m->release(*problems);
                *problems = NULL;
            }
        }
    }
    return msg_result(m->core, "CopyProps", hr);
}

/* ---------- IAttach ---------- */

static HRESULT WINAPI attach_query(IAttach *iface, REFIID iid, void **out)
{
    if (!out) return MAPI_E_INVALID_PARAMETER;
    *out = NULL;
    if (!iid) return MAPI_E_INVALID_PARAMETER;
    if (!msg_attach_iid(iid)) return MAPI_E_INTERFACE_NOT_SUPPORTED;
    InterlockedIncrement(&msg_attach_of(iface)->references);
    *out = iface;
    return S_OK;
}

static ULONG WINAPI attach_addref(IAttach *iface) { return (ULONG)InterlockedIncrement(&msg_attach_of(iface)->references); }

static ULONG WINAPI attach_release(IAttach *iface)
{
    MsgAttach *a = msg_attach_of(iface);
    Msg *m = a->message;
    EnterCriticalSection(msg_lock(m)); /* 歸零只在樹鎖內，OpenAttach 才能安全重用開啟中的物件 */
    const LONG left = InterlockedDecrement(&a->references);
    if (!left) {
        MsgRecord *r = msg_record(m, a->number);
        if (r && r->open == a) r->open = NULL;
        if (a->storage) {
            a->storage->lpVtbl->Release(a->storage);
            a->storage = NULL;
        }
    }
    LeaveCriticalSection(msg_lock(m));
    if (left) return (ULONG)left;
    a->core->iface.lpVtbl->Release(&a->core->iface);
    HeapFree(GetProcessHeap(), 0, a);
    m->iface.lpVtbl->Release(&m->iface);
    return 0;
}

static HRESULT WINAPI attach_last_error(IAttach *iface, HRESULT code, ULONG flags, LPMAPIERROR *out)
{
    return prop_last_error(&msg_attach_of(iface)->core->iface, code, flags, out);
}

static HRESULT WINAPI attach_save_changes(IAttach *iface, ULONG flags)
{
    MsgAttach *a = msg_attach_of(iface);
    Msg *m = a->message;
    HRESULT hr = msg_save_flags(flags);
    if (FAILED(hr)) return prop_result(a->core, "SaveChanges", hr);
    EnterCriticalSection(msg_lock(m));
    hr = msg_closed(m) ? MAPI_E_INVALID_OBJECT : !a->writable ? MAPI_E_NO_ACCESS : S_OK;
    MsgRecord *r = SUCCEEDED(hr) ? msg_record(m, a->number) : NULL;
    if (SUCCEEDED(hr) && (!r || r->deleted)) hr = MAPI_E_OBJECT_DELETED;
    if (SUCCEEDED(hr)) hr = msg_attach_storage(a, TRUE);
    BOOL object = FALSE;
    ULONG method = 0;
    if (SUCCEEDED(hr)) msg_attach_kind(a, &object, &method);
    if (SUCCEEDED(hr) && !object && !a->embedded) { /* 資料物件已刪除：移除其子儲存體 */
        const HRESULT destroyed = a->storage->lpVtbl->DestroyElement(a->storage, msg_data_object_name);
        if (FAILED(destroyed) && destroyed != STG_E_FILENOTFOUND) hr = destroyed;
    }
    if (SUCCEEDED(hr)) {
        static const BYTE header[MSG_CHILD_HEADER] = {0};
        hr = msg_save_core(a->storage, a->core, header, MSG_CHILD_HEADER, method == ATTACH_OLE ? 4 : 1);
    }
    if (SUCCEEDED(hr)) hr = a->storage->lpVtbl->Commit(a->storage, STGC_DEFAULT);
    /* 附件表列：不含附件資料（大型值） */
    LPSPropTagArray tags = NULL;
    if (SUCCEEDED(hr)) {
        PropData *d = a->core;
        EnterCriticalSection(&d->lock);
        tags = HeapAlloc(GetProcessHeap(), 0, CbNewSPropTagArray(d->count ? d->count : 1));
        if (tags) {
            tags->cValues = 0;
            for (ULONG i = 0; i < d->count; ++i)
                if (d->items[i].value && PROP_ID(d->items[i].tag) != MSG_DATA_OBJ_ID) tags->aulPropTag[tags->cValues++] = d->items[i].tag;
        }
        LeaveCriticalSection(&d->lock);
        if (!tags) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    }
    ULONG count = 0;
    LPSPropValue row = NULL;
    if (SUCCEEDED(hr) && tags->cValues) {
        hr = prop_get(a->core, tags, 0, &count, &row);
        if (hr == MAPI_W_ERRORS_RETURNED) hr = S_OK; /* 期間被刪除者為 PT_ERROR，放入表格時略過 */
    }
    HeapFree(GetProcessHeap(), 0, tags);
    if (SUCCEEDED(hr)) {
        if (r->row) m->release(r->row);
        r->row = row;
        r->row_count = count;
        r->saved = TRUE;
        ++r->generation;
        row = NULL;
        hr = prop_save(&a->core->iface, flags);
        if (SUCCEEDED(hr) && (flags & KEEP_OPEN_READONLY)) a->writable = FALSE;
    }
    if (row) m->release(row);
    LeaveCriticalSection(msg_lock(m));
    return msg_result(a->core, "SaveChanges", hr);
}

#define ATTACH_ALIVE(a, method)                                                                    \
    do {                                                                                           \
        if (msg_closed((a)->message)) return prop_result((a)->core, method, MAPI_E_INVALID_OBJECT); \
    } while (0)

static HRESULT WINAPI attach_get_props(IAttach *iface, LPSPropTagArray tags, ULONG flags, ULONG *count, LPSPropValue *out)
{
    MsgAttach *a = msg_attach_of(iface);
    ATTACH_ALIVE(a, "GetProps");
    return prop_get_props(&a->core->iface, tags, flags, count, out);
}

static HRESULT WINAPI attach_get_list(IAttach *iface, ULONG flags, LPSPropTagArray *out)
{
    MsgAttach *a = msg_attach_of(iface);
    ATTACH_ALIVE(a, "GetPropList");
    return prop_get_list(&a->core->iface, flags, out);
}

static HRESULT WINAPI attach_open_property(IAttach *iface, ULONG tag, LPCIID iid, ULONG options, ULONG flags, LPUNKNOWN *out)
{
    MsgAttach *a = msg_attach_of(iface);
    Msg *m = a->message;
    if (!out) return prop_result(a->core, "OpenProperty", MAPI_E_INVALID_PARAMETER);
    *out = NULL;
    ATTACH_ALIVE(a, "OpenProperty");
    if (tag != PR_ATTACH_DATA_OBJ) return prop_open_property(&a->core->iface, tag, iid, options, flags, out);
    if (!iid || IsBadReadPtr(iid, sizeof(IID))) return prop_result(a->core, "OpenProperty", MAPI_E_INVALID_PARAMETER);
    if (flags & ~(MAPI_MODIFY | MAPI_CREATE | MAPI_DEFERRED_ERRORS)) return prop_result(a->core, "OpenProperty", MAPI_E_UNKNOWN_FLAGS);
    const BOOL message = storage_iid(iid, 0x00020307), storage = storage_iid(iid, 0x0000000b);
    if (!message && !storage) return prop_result(a->core, "OpenProperty", MAPI_E_INTERFACE_NOT_SUPPORTED);
    const BOOL modify = (flags & (MAPI_MODIFY | MAPI_CREATE)) != 0;
    EnterCriticalSection(msg_lock(m));
    HRESULT hr = msg_closed(m) ? MAPI_E_INVALID_OBJECT : modify && !a->writable ? MAPI_E_NO_ACCESS : S_OK;
    if (SUCCEEDED(hr) && message && a->embedded) { /* 已開啟的內嵌訊息：傳回同一物件 */
        InterlockedIncrement(&a->embedded->references);
        *out = (LPUNKNOWN)&a->embedded->iface;
        LeaveCriticalSection(msg_lock(m));
        return S_OK;
    }
    if (SUCCEEDED(hr)) {
        hr = msg_attach_storage(a, (flags & MAPI_CREATE) != 0);
        if (hr == STG_E_FILENOTFOUND) hr = MAPI_E_NOT_FOUND;
    }
    IStorage *sub = NULL;
    if (SUCCEEDED(hr)) {
        if (flags & MAPI_CREATE)
            hr = a->storage->lpVtbl->CreateStorage(a->storage, msg_data_object_name, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &sub);
        else
            hr = a->storage->lpVtbl->OpenStorage(a->storage, msg_data_object_name, NULL,
                                                 (modify ? STGM_READWRITE : STGM_READ) | STGM_SHARE_EXCLUSIVE, NULL, 0, &sub);
        if (hr == STG_E_FILENOTFOUND) hr = MAPI_E_NOT_FOUND;
    }
    if (SUCCEEDED(hr) && message) {
        Msg *e = NULL;
        hr = msg_open(sub, a, m->allocate, m->more, m->release, m->malloc, m->support, m->flags & MAPI_UNICODE, modify, &e);
        sub->lpVtbl->Release(sub);
        sub = NULL;
        if (SUCCEEDED(hr)) {
            a->embedded = e;
            *out = (LPUNKNOWN)&e->iface;
        }
    } else if (SUCCEEDED(hr)) {
        *out = (LPUNKNOWN)sub; /* 自訂附件儲存體直接交給呼叫端 */
    }
    if (SUCCEEDED(hr) && (flags & MAPI_CREATE)) { /* 資料物件佔位，寫入時成為 PT_OBJECT 項目 */
        EnterCriticalSection(&a->core->lock);
        PropDataItem *item = prop_claim(a->core, MSG_DATA_OBJ_ID);
        if (item) {
            if (item->value) a->core->release(item->value);
            item->value = NULL;
            item->tag = PR_ATTACH_DATA_OBJ;
            item->deleted = FALSE;
            item->access = IPROP_READWRITE | IPROP_DIRTY;
        }
        LeaveCriticalSection(&a->core->lock);
        if (!item) {
            hr = MAPI_E_NOT_ENOUGH_MEMORY;
            if (message) {
                Msg *e = a->embedded;
                LeaveCriticalSection(msg_lock(m));
                *out = NULL;
                e->iface.lpVtbl->Release(&e->iface);
                return prop_result(a->core, "OpenProperty", hr);
            }
            ((IStorage *)*out)->lpVtbl->Release((IStorage *)*out);
            *out = NULL;
        }
    }
    LeaveCriticalSection(msg_lock(m));
    return msg_result(a->core, "OpenProperty", hr);
}

static HRESULT WINAPI attach_set_props(IAttach *iface, ULONG count, LPSPropValue props, LPSPropProblemArray *problems)
{
    MsgAttach *a = msg_attach_of(iface);
    ATTACH_ALIVE(a, "SetProps");
    return prop_set_props(&a->core->iface, count, props, problems);
}

static HRESULT WINAPI attach_delete_props(IAttach *iface, LPSPropTagArray tags, LPSPropProblemArray *problems)
{
    MsgAttach *a = msg_attach_of(iface);
    ATTACH_ALIVE(a, "DeleteProps");
    return prop_delete_props(&a->core->iface, tags, problems);
}

/* 複製附件資料物件：內嵌訊息遞迴 CopyTo，自訂儲存體以 IStorage::CopyTo */
static HRESULT msg_attach_copy_data(MsgAttach *a, LPVOID destination, ULONG flags)
{
    BOOL object = FALSE;
    ULONG method = 0;
    msg_attach_kind(a, &object, &method);
    if (!object) return S_OK;
    IUnknown *unknown = destination;
    LPMAPIPROP target = NULL;
    if (FAILED(unknown->lpVtbl->QueryInterface(unknown, &msg_iid_prop, (void **)&target)) || !target) return S_OK;
    const BOOL embedded = method != ATTACH_OLE;
    const IID *iid = embedded ? &msg_iid_message : &msg_iid_storage;
    HRESULT hr = S_OK;
    IUnknown *existing = NULL;
    if ((flags & MAPI_NOREPLACE) && SUCCEEDED(target->lpVtbl->OpenProperty(target, PR_ATTACH_DATA_OBJ, iid, 0, 0, &existing)) && existing) {
        existing->lpVtbl->Release(existing);
        target->lpVtbl->Release(target);
        return S_OK;
    }
    IUnknown *source = NULL, *copy = NULL;
    hr = attach_open_property(&a->iface, PR_ATTACH_DATA_OBJ, iid, 0, 0, &source);
    if (SUCCEEDED(hr)) hr = target->lpVtbl->OpenProperty(target, PR_ATTACH_DATA_OBJ, iid, STGM_READWRITE, MAPI_CREATE | MAPI_MODIFY, &copy);
    if (SUCCEEDED(hr) && embedded) {
        LPMESSAGE from = (LPMESSAGE)source, to = (LPMESSAGE)copy;
        hr = from->lpVtbl->CopyTo(from, 0, NULL, NULL, 0, NULL, &msg_iid_message, to, 0, NULL);
        if (SUCCEEDED(hr)) hr = to->lpVtbl->SaveChanges(to, 0);
    } else if (SUCCEEDED(hr)) {
        IStorage *from = (IStorage *)source, *to = (IStorage *)copy;
        hr = from->lpVtbl->CopyTo(from, 0, NULL, NULL, to);
        if (SUCCEEDED(hr)) hr = to->lpVtbl->Commit(to, STGC_DEFAULT);
    }
    if (copy) copy->lpVtbl->Release(copy);
    if (source) source->lpVtbl->Release(source);
    target->lpVtbl->Release(target);
    if (SUCCEEDED(hr) && (flags & MAPI_MOVE)) { /* 移動：刪除來源的資料物件佔位 */
        EnterCriticalSection(&a->core->lock);
        const ULONG index = prop_find(a->core, MSG_DATA_OBJ_ID);
        if (a->core->access == IPROP_READONLY) hr = MAPI_E_NO_ACCESS;
        else if (index < a->core->count && (a->core->items[index].mandatory || (a->core->items[index].access & IPROP_READONLY))) hr = MAPI_E_NO_ACCESS;
        else if (index < a->core->count) prop_remove(a->core, index);
        LeaveCriticalSection(&a->core->lock);
    }
    return SUCCEEDED(hr) ? S_OK : hr;
}

/* 屬性（CopyTo 時扣除 PR_ATTACH_NUM）＋資料物件 */
static HRESULT msg_attach_copy(MsgAttach *a, const SPropTagArray *include, const SPropTagArray *exclude, BOOL data,
                               LPMAPIPROGRESS progress, LPCIID iface_id, LPVOID destination, ULONG flags, LPSPropProblemArray *problems)
{
    LPSPropTagArray merged = NULL;
    if (!include) {
        const ULONG count = exclude ? exclude->cValues : 0;
        merged = HeapAlloc(GetProcessHeap(), 0, CbNewSPropTagArray(count + 1));
        if (!merged) return MAPI_E_NOT_ENOUGH_MEMORY;
        merged->cValues = count + 1;
        for (ULONG i = 0; i < count; ++i) merged->aulPropTag[i] = exclude->aulPropTag[i];
        merged->aulPropTag[count] = PR_ATTACH_NUM;
    }
    HRESULT hr = prop_copy(a->core, include, merged, progress, iface_id, destination, flags, problems);
    HeapFree(GetProcessHeap(), 0, merged);
    if (include) msg_strip_problems(a->core->release, problems, MSG_DATA_OBJ_ID, MSG_DATA_OBJ_ID);
    if (SUCCEEDED(hr) && data) {
        const HRESULT copied = msg_attach_copy_data(a, destination, flags);
        if (FAILED(copied)) {
            hr = copied;
            if (problems && *problems) {
                a->core->release(*problems);
                *problems = NULL;
            }
        }
    }
    return hr;
}

static HRESULT WINAPI attach_copy_to(IAttach *iface, ULONG excluded_count, LPCIID excluded, LPSPropTagArray exclude, ULONG ui,
                                     LPMAPIPROGRESS progress, LPCIID iface_id, LPVOID destination, ULONG flags, LPSPropProblemArray *problems)
{
    MsgAttach *a = msg_attach_of(iface);
    (void)ui;
    if (problems) *problems = NULL;
    BOOL children = TRUE;
    HRESULT hr = msg_excluded(excluded_count, excluded, 0x00020308, &children);
    if (SUCCEEDED(hr) && exclude && (prop_bad_tags(exclude) || !exclude->cValues || exclude->cValues > 0x3ffffff0u)) hr = MAPI_E_INVALID_PARAMETER;
    if (SUCCEEDED(hr)) hr = prop_copy_arguments(iface_id, destination, flags);
    if (SUCCEEDED(hr) && msg_closed(a->message)) hr = MAPI_E_INVALID_OBJECT;
    if (SUCCEEDED(hr) && destination == (LPVOID)iface) hr = MAPI_E_NO_ACCESS;
    if (FAILED(hr)) return prop_result(a->core, "CopyTo", hr);
    hr = msg_attach_copy(a, NULL, exclude, children && !prop_listed(exclude, MSG_DATA_OBJ_ID), progress, iface_id, destination, flags, problems);
    return msg_result(a->core, "CopyTo", hr);
}

static HRESULT WINAPI attach_copy_props(IAttach *iface, LPSPropTagArray include, ULONG ui, LPMAPIPROGRESS progress, LPCIID iface_id,
                                        LPVOID destination, ULONG flags, LPSPropProblemArray *problems)
{
    MsgAttach *a = msg_attach_of(iface);
    (void)ui;
    if (problems) *problems = NULL;
    HRESULT hr = prop_bad_tags(include) ? MAPI_E_INVALID_PARAMETER : prop_copy_arguments(iface_id, destination, flags);
    if (SUCCEEDED(hr) && msg_closed(a->message)) hr = MAPI_E_INVALID_OBJECT;
    if (SUCCEEDED(hr) && destination == (LPVOID)iface) hr = MAPI_E_NO_ACCESS;
    if (FAILED(hr)) return prop_result(a->core, "CopyProps", hr);
    hr = msg_attach_copy(a, include, NULL, prop_listed(include, MSG_DATA_OBJ_ID), progress, iface_id, destination, flags, problems);
    return msg_result(a->core, "CopyProps", hr);
}

static HRESULT WINAPI attach_names_from_ids(IAttach *iface, LPSPropTagArray *tags, LPGUID set, ULONG flags, ULONG *count, LPMAPINAMEID **out)
{
    MsgAttach *a = msg_attach_of(iface);
    ATTACH_ALIVE(a, "GetNamesFromIDs");
    return prop_names_from_ids(&a->core->iface, tags, set, flags, count, out);
}

static HRESULT WINAPI attach_ids_from_names(IAttach *iface, ULONG count, LPMAPINAMEID *names, ULONG flags, LPSPropTagArray *out)
{
    MsgAttach *a = msg_attach_of(iface);
    ATTACH_ALIVE(a, "GetIDsFromNames");
    return prop_ids_from_names(&a->core->iface, count, names, flags, out);
}

static IMessageVtbl msg_vtable = {
    msg_query, msg_addref, msg_release, msg_last_error, msg_save_changes, msg_get_props, msg_get_list, msg_open_property,
    msg_set_props, msg_delete_props, msg_copy_to, msg_copy_props, msg_names_from_ids, msg_ids_from_names,
    msg_attachment_table, msg_open_attach, msg_create_attach, msg_delete_attach, msg_recipient_table, msg_modify_recipients,
    msg_submit, msg_set_read_flag,
};

static IAttachVtbl msg_attach_vtable = {
    attach_query, attach_addref, attach_release, attach_last_error, attach_save_changes, attach_get_props, attach_get_list,
    attach_open_property, attach_set_props, attach_delete_props, attach_copy_to, attach_copy_props, attach_names_from_ids,
    attach_ids_from_names,
};

/* ---------- 匯出 ---------- */

STDAPI_(SCODE) OpenIMsgSession(LPMALLOC malloc, ULONG flags, LPMSGSESS *out)
{
    if (!out || IsBadWritePtr(out, sizeof(*out))) return MAPI_E_INVALID_PARAMETER;
    *out = NULL;
    if (!malloc) return MAPI_E_INVALID_PARAMETER;
    if (flags) return MAPI_E_UNKNOWN_FLAGS;
    struct _MSGSESS *session = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*session));
    if (!session) return MAPI_E_NOT_ENOUGH_MEMORY;
    malloc->lpVtbl->AddRef(malloc);
    session->malloc = malloc;
    *out = session;
    return S_OK;
}

STDAPI_(void) CloseIMsgSession(LPMSGSESS session)
{
    if (!session) return;
    AcquireSRWLockExclusive(&msg_sessions);
    for (Msg *m = session->first; m;) {
        Msg *next = m->next_in_session;
        EnterCriticalSection(&m->tree);
        InterlockedExchange(&m->closed, 1);
        msg_close_tree(m);
        LeaveCriticalSection(&m->tree);
        m->session = NULL;
        m->next_in_session = NULL;
        m = next;
    }
    session->first = NULL;
    ReleaseSRWLockExclusive(&msg_sessions);
    session->malloc->lpVtbl->Release(session->malloc);
    HeapFree(GetProcessHeap(), 0, session);
}

/* IMAPISupport 開頭的方法（mapispi.h 與本檔其他標頭衝突，只宣告用到的部分） */
typedef struct MsgSupportVtbl {
    HRESULT(STDMETHODCALLTYPE *QueryInterface)(void *self, REFIID iid, void **out);
    ULONG(STDMETHODCALLTYPE *AddRef)(void *self);
    ULONG(STDMETHODCALLTYPE *Release)(void *self);
    HRESULT(STDMETHODCALLTYPE *GetLastError)(void *self, HRESULT code, ULONG flags, LPMAPIERROR *out);
    HRESULT(STDMETHODCALLTYPE *GetMemAllocRoutines)(void *self, LPALLOCATEBUFFER *allocate, LPALLOCATEMORE *more, LPFREEBUFFER *release);
} MsgSupportVtbl;

/* 有支援物件時，缺少的配置器以 IMAPISupport::GetMemAllocRoutines 補上 */
static void msg_support_allocators(LPVOID support, LPALLOCATEBUFFER *allocate, LPALLOCATEMORE *more, LPFREEBUFFER *release)
{
    if ((*allocate && *more && *release) || !support || IsBadReadPtr(support, sizeof(void *))) return;
    static const GUID iid_support = {0x0002030f, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
    IUnknown *unknown = support;
    void *queried = NULL;
    if (FAILED(unknown->lpVtbl->QueryInterface(unknown, &iid_support, &queried)) || !queried) return;
    const MsgSupportVtbl *vtable = *(const MsgSupportVtbl *const *)queried;
    LPALLOCATEBUFFER a = NULL;
    LPALLOCATEMORE b = NULL;
    LPFREEBUFFER c = NULL;
    if (SUCCEEDED(vtable->GetMemAllocRoutines(queried, &a, &b, &c))) {
        if (!*allocate) *allocate = a;
        if (!*more) *more = b;
        if (!*release) *release = c;
    }
    vtable->Release(queried);
}

STDAPI_(SCODE) OpenIMsgOnIStg(LPMSGSESS session, LPALLOCATEBUFFER allocate, LPALLOCATEMORE more, LPFREEBUFFER release, LPMALLOC malloc,
                            LPVOID support, LPSTORAGE storage, MSGCALLRELEASE *callback, ULONG caller_data, ULONG flags, LPMESSAGE *out)
{
    if (!out || IsBadWritePtr(out, sizeof(*out))) return MAPI_E_INVALID_PARAMETER;
    *out = NULL;
    if (flags & ~(IMSG_NO_ISTG_COMMIT | MAPI_UNICODE)) return MAPI_E_UNKNOWN_FLAGS;
    msg_support_allocators(support, &allocate, &more, &release); /* 文件：有 lpMapiSup 時三個配置器可省略 */
    if (!allocate || !more || !release || !storage) return MAPI_E_INVALID_PARAMETER;
    STATSTG stat;
    HRESULT hr = storage->lpVtbl->Stat(storage, &stat, STATFLAG_NONAME);
    if (FAILED(hr)) return msg_scode(hr);
    const BOOL writable = (stat.grfMode & (STGM_WRITE | STGM_READWRITE)) != 0;
    Msg *m = NULL;
    hr = msg_open(storage, NULL, allocate, more, release, malloc, (IUnknown *)support, flags, writable, &m);
    if (FAILED(hr)) return msg_scode(hr);
    m->callback = callback;
    m->caller_data = caller_data;
    if (session) {
        AcquireSRWLockExclusive(&msg_sessions);
        m->session = session;
        m->next_in_session = session->first;
        session->first = m;
        ReleaseSRWLockExclusive(&msg_sessions);
    }
    *out = &m->iface;
    return S_OK;
}

/* 識別本檔的 IMessage／IAttach，傳回其屬性物件與所屬訊息 */
static PropData *msg_attribute_target(LPVOID object, Msg **owner)
{
    if (!object || IsBadReadPtr(object, sizeof(void *))) return NULL;
    const void *vtable = *(const void *const *)object;
    if (vtable == (const void *)&msg_vtable) {
        *owner = object;
        return ((Msg *)object)->core;
    }
    if (vtable == (const void *)&msg_attach_vtable) {
        *owner = ((MsgAttach *)object)->message;
        return ((MsgAttach *)object)->core;
    }
    return NULL;
}

STDAPI GetAttribIMsgOnIStg(LPVOID object, LPSPropTagArray tags, LPSPropAttrArray *out)
{
    if (!out || IsBadWritePtr(out, sizeof(*out))) return MAPI_E_INVALID_PARAMETER;
    *out = NULL;
    Msg *owner = NULL;
    PropData *d = msg_attribute_target(object, &owner);
    if (!d || prop_bad_tags(tags)) return MAPI_E_INVALID_PARAMETER;
    if (msg_closed(owner)) return MAPI_E_INVALID_OBJECT;
    LPSPropAttrArray attributes = NULL;
    HRESULT hr = d->allocate((ULONG)CbNewSPropAttrArray(tags->cValues), (void **)&attributes);
    if (SUCCEEDED(hr) && !attributes) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    if (FAILED(hr)) return hr;
    EnterCriticalSection(&d->lock);
    attributes->cValues = tags->cValues;
    for (ULONG i = 0; i < tags->cValues; ++i) {
        const ULONG index = prop_find(d, PROP_ID(tags->aulPropTag[i]));
        if (index == d->count || !prop_tag_matches(d->items[index].tag, tags->aulPropTag[i])) {
            attributes->aPropAttr[i] = PROPATTR_NOT_PRESENT;
            continue;
        }
        const PropDataItem *item = &d->items[index];
        attributes->aPropAttr[i] = PROPATTR_READABLE | (item->access & IPROP_READWRITE ? PROPATTR_WRITEABLE : 0) |
                                   (item->mandatory ? PROPATTR_MANDATORY : 0);
    }
    LeaveCriticalSection(&d->lock);
    *out = attributes;
    return S_OK;
}

STDAPI SetAttribIMsgOnIStg(LPVOID object, LPSPropTagArray tags, LPSPropAttrArray attributes, LPSPropProblemArray *problems)
{
    if (problems) {
        if (IsBadWritePtr(problems, sizeof(*problems))) return MAPI_E_INVALID_PARAMETER;
        *problems = NULL;
    }
    Msg *owner = NULL;
    PropData *d = msg_attribute_target(object, &owner);
    if (!d || prop_bad_tags(tags) || !attributes || IsBadReadPtr(attributes, offsetof(SPropAttrArray, aPropAttr)) ||
        attributes->cValues != tags->cValues || IsBadReadPtr(attributes, (UINT)CbNewSPropAttrArray(tags->cValues)))
        return MAPI_E_INVALID_PARAMETER;
    for (ULONG i = 0; i < attributes->cValues; ++i)
        if (attributes->aPropAttr[i] & ~(PROPATTR_MANDATORY | PROPATTR_READABLE | PROPATTR_WRITEABLE)) return MAPI_E_INVALID_PARAMETER;
    if (msg_closed(owner)) return MAPI_E_INVALID_OBJECT;
    PropProblems list = {0};
    EnterCriticalSection(&d->lock);
    HRESULT hr = d->access == IPROP_READONLY ? MAPI_E_NO_ACCESS : S_OK;
    for (ULONG i = 0; SUCCEEDED(hr) && i < tags->cValues; ++i) {
        const ULONG index = prop_find(d, PROP_ID(tags->aulPropTag[i]));
        if (index == d->count || !prop_tag_matches(d->items[index].tag, tags->aulPropTag[i])) {
            if (!prop_problem(&list, i, tags->aulPropTag[i], MAPI_E_NOT_FOUND)) hr = MAPI_E_NOT_ENOUGH_MEMORY;
            continue;
        }
        PropDataItem *item = &d->items[index];
        const ULONG attribute = attributes->aPropAttr[i];
        item->mandatory = (attribute & PROPATTR_MANDATORY) != 0;
        item->access = (item->access & (IPROP_CLEAN | IPROP_DIRTY)) | (attribute & PROPATTR_WRITEABLE ? IPROP_READWRITE : IPROP_READONLY);
    }
    LeaveCriticalSection(&d->lock);
    return prop_problems_out(d, &list, hr, problems);
}
