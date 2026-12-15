/* MAPI 項目識別碼的文字形式、複合識別碼與儲存體錯誤碼對應（mapi32 HrSzFromEntryID 系列、MapStorageSCode）。
   Microsoft 文件只說明文字形式是 ASCII、複合識別碼由 HrDecomposeEID 拆開；兩種格式都不公開，呼叫端只能交回同一組函式。本實作的格式：
   - 文字形式：每個位元組兩個大寫十六進位字元（與 HexFromBin 相同），不加前後綴。
   - 複合識別碼：ENTRYID｛abFlags 全 0｝＋本實作的 MAPIUID（16 位元組）＋ULONG 存放區 ENTRYID 長度＋存放區 ENTRYID＋訊息 ENTRYID。
     存放區以 IMAPISession::GetMsgStoresTable 依 PR_RECORD_KEY 找到 PR_ENTRYID；存放區記錄鍵長度為 0 時直接複製訊息識別碼。
   輸出一律以 MAPIAllocateBuffer 配置，由呼叫端以 MAPIFreeBuffer 釋放；HrDecomposeEID 依文件在成功時釋放傳入的識別碼。 */
#include <mapix.h>
#include <mapiutil.h>
#include <mapitags.h>

static const BYTE compound_eid_uid[16] = {0x41,0x4a,0x43,0x45,0x49,0x44,0x7a,0x4d,0x9e,0x31,0x5c,0x0b,0xd2,0x66,0x18,0xa7};
enum { COMPOUND_EID_HEADER = 4 + 16 + 4 };

/* mapicode.h 的 MAKE_MAPI_E 錯誤碼（FACILITY_ITF 下的碼值） */
static const unsigned short mapi_error_codes[] = {
    0x102, 0x103, 0x105, 0x106, 0x107, 0x108, 0x109, 0x10A, 0x10B, 0x10D, 0x10E, 0x10F,
    0x110, 0x111, 0x112, 0x113, 0x114, 0x115, 0x116, 0x117, 0x118, 0x119, 0x11A, 0x11B,
    0x11C, 0x11D, 0x11E, 0x11F, 0x120, 0x121, 0x122, 0x123, 0x124, 0x200, 0x201, 0x202,
    0x301, 0x302, 0x303, 0x304, 0x305, 0x306, 0x307, 0x400, 0x401, 0x402, 0x403, 0x405,
    0x500, 0x501, 0x502, 0x600, 0x601, 0x602, 0x604, 0x605, 0x606, 0x607, 0x608, 0x609,
    0x60A, 0x60B, 0x700,
};

SCODE WINAPI MapStorageSCode(SCODE code)
{
    if (SUCCEEDED(code)) return S_OK;
    switch (code) {
    case STG_E_INSUFFICIENTMEMORY: case E_OUTOFMEMORY: return MAPI_E_NOT_ENOUGH_MEMORY;
    case STG_E_ACCESSDENIED: case STG_E_LOCKVIOLATION: case STG_E_SHAREVIOLATION: case STG_E_DISKISWRITEPROTECTED:
    case E_ACCESSDENIED: return MAPI_E_NO_ACCESS;
    case STG_E_FILENOTFOUND: case STG_E_PATHNOTFOUND: case STG_E_NOMOREFILES: return MAPI_E_NOT_FOUND;
    case STG_E_MEDIUMFULL: return MAPI_E_NOT_ENOUGH_DISK;
    case STG_E_INVALIDPARAMETER: case STG_E_INVALIDPOINTER: case STG_E_INVALIDFLAG: case STG_E_INVALIDFUNCTION:
    case STG_E_INVALIDNAME: case E_INVALIDARG: case E_POINTER: return MAPI_E_INVALID_PARAMETER;
    case STG_E_FILEALREADYEXISTS: return MAPI_E_COLLISION;
    case STG_E_READFAULT: case STG_E_WRITEFAULT: case STG_E_SEEKERROR: case STG_E_CANTSAVE: return MAPI_E_DISK_ERROR;
    case STG_E_TOOMANYOPENFILES: return MAPI_E_NOT_ENOUGH_RESOURCES;
    case STG_E_INVALIDHEADER: case STG_E_DOCFILECORRUPT: case STG_E_UNKNOWN: return MAPI_E_CORRUPT_DATA;
    case STG_E_OLDFORMAT: case STG_E_OLDDLL: return MAPI_E_VERSION;
    case STG_E_REVERTED: return MAPI_E_OBJECT_DELETED;
    case STG_E_NOTCURRENT: return MAPI_E_OBJECT_CHANGED;
    case E_NOINTERFACE: return MAPI_E_INTERFACE_NOT_SUPPORTED;
    case E_NOTIMPL: return MAPI_E_NO_SUPPORT;
    default:
        /* 已是 MAPI 定義的錯誤碼（mapicode.h 的 MAKE_MAPI_E 值）時原樣傳回；其他 FACILITY_ITF 錯誤（OLE_E_*、CO_E_* 等）
           與沒有對應的錯誤一律 MAPI_E_CALL_FAILED */
        if ((ULONG)code >> 16 == 0x8004)
            for (ULONG i = 0; i < sizeof(mapi_error_codes) / sizeof(mapi_error_codes[0]); ++i)
                if (HRESULT_CODE(code) == mapi_error_codes[i]) return code;
        return MAPI_E_CALL_FAILED;
    }
}

static HRESULT entry_id_copy(ULONG size, const void *source, LPENTRYID *out)
{
    void *copy = NULL;
    HRESULT hr = MAPIAllocateBuffer(size ? size : 1, &copy);
    if (FAILED(hr)) return hr;
    copy_bytes(copy, source, size);
    *out = copy;
    return S_OK;
}

HRESULT WINAPI HrSzFromEntryID(ULONG size, LPENTRYID entry, LPSTR *out)
{
    static const char digits[] = "0123456789ABCDEF";
    if (!out || (size && !entry)) return MAPI_E_INVALID_PARAMETER;
    *out = NULL;
    if (size > (0xffffffffu - 1) / 2) return MAPI_E_NOT_ENOUGH_MEMORY;
    char *text = NULL;
    HRESULT hr = MAPIAllocateBuffer(size * 2 + 1, (void **)&text);
    if (FAILED(hr)) return hr;
    const BYTE *bytes = (const BYTE *)entry;
    for (ULONG i = 0; i < size; ++i) {
        text[2 * i] = digits[bytes[i] >> 4];
        text[2 * i + 1] = digits[bytes[i] & 15];
    }
    text[size * 2] = 0;
    *out = text;
    return S_OK;
}

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

HRESULT WINAPI HrEntryIDFromSz(LPSTR text, ULONG *size, LPENTRYID *out)
{
    if (!text || !size || !out) return MAPI_E_INVALID_PARAMETER;
    *size = 0;
    *out = NULL;
    ULONG length = 0;
    while (text[length]) {
        if (length == 0xfffffffeu) return MAPI_E_INVALID_ENTRYID;
        ++length;
    }
    if (!length || (length & 1)) return MAPI_E_INVALID_ENTRYID;
    for (ULONG i = 0; i < length; ++i)
        if (hex_digit(text[i]) < 0) return MAPI_E_INVALID_ENTRYID;
    BYTE *bytes = NULL;
    HRESULT hr = MAPIAllocateBuffer(length / 2, (void **)&bytes);
    if (FAILED(hr)) return hr;
    for (ULONG i = 0; i < length / 2; ++i)
        bytes[i] = (BYTE)(hex_digit(text[2 * i]) << 4 | hex_digit(text[2 * i + 1]));
    *size = length / 2;
    *out = (LPENTRYID)bytes;
    return S_OK;
}

/* 依記錄鍵在工作階段的訊息存放區表找存放區 ENTRYID（以 MAPIAllocateBuffer 配置的複本） */
static HRESULT store_entry_from_record_key(LPMAPISESSION session, ULONG key_size, const BYTE *key, ULONG *size, LPENTRYID *out)
{
    static const SizedSPropTagArray(2, columns) = {2, {PR_ENTRYID, PR_RECORD_KEY}};
    LPMAPITABLE table = NULL;
    HRESULT hr = session->lpVtbl->GetMsgStoresTable(session, 0, &table);
    if (FAILED(hr)) return hr;
    if (!table) return MAPI_E_CALL_FAILED;
    hr = table->lpVtbl->SetColumns(table, (LPSPropTagArray)&columns, 0);
    if (SUCCEEDED(hr)) hr = table->lpVtbl->SeekRow(table, BOOKMARK_BEGINNING, 0, NULL);
    BOOL found = FALSE;
    while (SUCCEEDED(hr) && !found) {
        LPSRowSet rows = NULL;
        hr = table->lpVtbl->QueryRows(table, 64, 0, &rows);
        if (FAILED(hr)) break;
        if (!rows || !rows->cRows) {
            if (rows) FreeProws(rows);
            break;
        }
        for (ULONG r = 0; r < rows->cRows && !found; ++r) {
            const SRow *row = &rows->aRow[r];
            const SPropValue *entry = NULL, *record = NULL;
            for (ULONG c = 0; c < row->cValues; ++c) {
                if (row->lpProps[c].ulPropTag == PR_ENTRYID) entry = &row->lpProps[c];
                else if (row->lpProps[c].ulPropTag == PR_RECORD_KEY) record = &row->lpProps[c];
            }
            if (!entry || !record || record->Value.bin.cb != key_size) continue;
            BOOL same = TRUE;
            for (ULONG i = 0; i < key_size && same; ++i) same = record->Value.bin.lpb[i] == key[i];
            if (!same) continue;
            hr = entry_id_copy(entry->Value.bin.cb, entry->Value.bin.lpb, out);
            if (SUCCEEDED(hr)) *size = entry->Value.bin.cb;
            found = TRUE;
        }
        FreeProws(rows);
    }
    table->lpVtbl->Release(table);
    if (FAILED(hr)) return hr;
    return found ? S_OK : MAPI_E_NOT_FOUND;
}

HRESULT WINAPI HrComposeEID(LPMAPISESSION session, ULONG key_size, LPBYTE key, ULONG message_size, LPENTRYID message,
                            ULONG *size, LPENTRYID *out)
{
    if (!size || !out || !message_size || !message || (key_size && !key)) return MAPI_E_INVALID_PARAMETER;
    *size = 0;
    *out = NULL;
    if (!key_size) {
        HRESULT hr = entry_id_copy(message_size, message, out);
        if (SUCCEEDED(hr)) *size = message_size;
        return hr;
    }
    if (!session) return MAPI_E_INVALID_PARAMETER;
    ULONG store_size = 0;
    LPENTRYID store = NULL;
    HRESULT hr = store_entry_from_record_key(session, key_size, key, &store_size, &store);
    if (FAILED(hr)) return hr;
    ULONG total = 0;
    if (store_size > 0xffffffffu - COMPOUND_EID_HEADER || message_size > 0xffffffffu - COMPOUND_EID_HEADER - store_size) {
        MAPIFreeBuffer(store);
        return MAPI_E_NOT_ENOUGH_MEMORY;
    }
    total = COMPOUND_EID_HEADER + store_size + message_size;
    BYTE *bytes = NULL;
    hr = MAPIAllocateBuffer(total, (void **)&bytes);
    if (SUCCEEDED(hr)) {
        for (unsigned i = 0; i < 4; ++i) bytes[i] = 0;
        copy_bytes(bytes + 4, compound_eid_uid, 16);
        bytes[20] = (BYTE)store_size;
        bytes[21] = (BYTE)(store_size >> 8);
        bytes[22] = (BYTE)(store_size >> 16);
        bytes[23] = (BYTE)(store_size >> 24);
        copy_bytes(bytes + COMPOUND_EID_HEADER, (const BYTE *)store, store_size);
        copy_bytes(bytes + COMPOUND_EID_HEADER + store_size, (const BYTE *)message, message_size);
        *size = total;
        *out = (LPENTRYID)bytes;
    }
    MAPIFreeBuffer(store);
    return hr;
}

HRESULT WINAPI HrDecomposeEID(LPMAPISESSION session, ULONG entry_size, LPENTRYID entry, ULONG *store_size, LPENTRYID *store,
                              ULONG *message_size, LPENTRYID *message)
{
    (void)session; /* 複合識別碼保存存放區 ENTRYID 本身，拆開時不需查詢工作階段 */
    if (!entry || !entry_size || !store_size || !store || !message_size || !message) return MAPI_E_INVALID_PARAMETER;
    *store_size = 0;
    *store = NULL;
    *message_size = 0;
    *message = NULL;
    const BYTE *bytes = (const BYTE *)entry;
    BOOL compound = entry_size > COMPOUND_EID_HEADER && !bytes[0] && !bytes[1] && !bytes[2] && !bytes[3];
    for (unsigned i = 0; compound && i < 16; ++i) compound = bytes[4 + i] == compound_eid_uid[i];
    ULONG stored = 0;
    if (compound) {
        stored = (ULONG)bytes[20] | (ULONG)bytes[21] << 8 | (ULONG)bytes[22] << 16 | (ULONG)bytes[23] << 24;
        compound = stored && stored < entry_size - COMPOUND_EID_HEADER;
    }
    HRESULT hr;
    if (!compound) {
        hr = entry_id_copy(entry_size, entry, message);
        if (FAILED(hr)) return hr;
        *message_size = entry_size;
    } else {
        hr = entry_id_copy(stored, bytes + COMPOUND_EID_HEADER, store);
        if (FAILED(hr)) return hr;
        ULONG rest = entry_size - COMPOUND_EID_HEADER - stored;
        hr = entry_id_copy(rest, bytes + COMPOUND_EID_HEADER + stored, message);
        if (FAILED(hr)) {
            MAPIFreeBuffer(*store);
            *store = NULL;
            return hr;
        }
        *store_size = stored;
        *message_size = rest;
    }
    MAPIFreeBuffer(entry); /* 文件：成功時釋放 pEID */
    return S_OK;
}

HRESULT WINAPI HrComposeMsgID(LPMAPISESSION session, ULONG key_size, LPBYTE key, ULONG message_size, LPENTRYID message, LPSTR *out)
{
    if (!out) return MAPI_E_INVALID_PARAMETER;
    *out = NULL;
    ULONG size = 0;
    LPENTRYID compound = NULL;
    HRESULT hr = HrComposeEID(session, key_size, key, message_size, message, &size, &compound);
    if (FAILED(hr)) return hr;
    hr = HrSzFromEntryID(size, compound, out);
    MAPIFreeBuffer(compound);
    return hr;
}

HRESULT WINAPI HrDecomposeMsgID(LPMAPISESSION session, LPSTR text, ULONG *store_size, LPENTRYID *store, ULONG *message_size, LPENTRYID *message)
{
    if (!text || !store_size || !store || !message_size || !message) return MAPI_E_INVALID_PARAMETER;
    *store_size = 0;
    *store = NULL;
    *message_size = 0;
    *message = NULL;
    ULONG size = 0;
    LPENTRYID compound = NULL;
    HRESULT hr = HrEntryIDFromSz(text, &size, &compound);
    if (FAILED(hr)) return hr;
    hr = HrDecomposeEID(session, size, compound, store_size, store, message_size, message); /* 成功時已釋放 compound */
    if (FAILED(hr)) MAPIFreeBuffer(compound);
    return hr;
}
