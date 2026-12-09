// ODBC 家族（二）：CRecordset 與 CFieldExchange 建構。版面、vtable 槽位與流程依 x86 MFC 14。
// 陳述式、游標、捲動與定位更新都交給引擎 odbc32；欄位交換的實際繫結由衍生類別 DoFieldExchange 內的 RFX 函式完成。
// 失敗語義：驅動錯誤經虛擬 ThrowDBException 擲出 CDBException，MFC 自訂錯誤碼用 AFX_SQL_ERROR_*。

enum { rs_dynaset, rs_snapshot, rs_forward_only, rs_dynamic };
enum { rs_none = 0, rs_read_only = 0x4, rs_append_only = 0x8, rs_skip_deleted = 0x10, rs_no_dirty_check = 0x20,
       rs_use_bookmarks = 0x100, rs_multi_row = 0x200, rs_user_buffers = 0x400, rs_extended_fetch = 0x800,
       rs_execute_direct = 0x2000, rs_optimize_bulk_add = 0x4000, rs_first_bulk_add = 0x8000 };
enum { rs_no_mode, rs_edit, rs_add_new };
enum { rs_optimistic, rs_pessimistic };
// CFieldExchange::FieldExchange 的操作碼。
enum { fx_bind_param, fx_rebind_param, fx_bind_column, fx_bind_for_update, fx_unbind_for_update, fx_fixup,
       fx_mark_add_new, fx_mark_update, fx_name, fx_name_value, fx_value, fx_set_null, fx_store, fx_load,
       fx_alloc_cache, fx_alloc_rows, fx_delete_rows };
#define RS_FIELD_DIRTY 0x1u
#define RS_FIELD_NULL 0x2u
#define RS_DEFAULT_FIELD_TYPE 0

typedef struct MfcODBCFieldInfo {
    MfcString name;
    SQLSMALLINT sql_type;
    SQLULEN precision;
    SQLSMALLINT scale, nullability;
} MfcODBCFieldInfo;

typedef struct MfcFieldInfo {
    void *data_cache;
    LONG_PTR length;
    int data_type;
    BYTE status;
} MfcFieldInfo;

typedef struct MfcFieldExchange {
    UINT operation;
    MfcRecordset *recordset;
    UINT field_type, field_found;
    MfcString *string;
    BOOL field;
    void *pv_field;
    const WCHAR *separator;
    UINT fields, params, param_fields;
    SQLHSTMT hstmt;
    LONG lb_fetch_size, lb_realloc_size;
} MfcFieldExchange;

typedef struct MfcRecordsetVtable {
    MfcSlot runtime_class, destroy, serialize, assert_valid, dump;
    BOOL (MFC_THISCALL *open)(MfcRecordset *, UINT, const WCHAR *, DWORD);
    void (MFC_THISCALL *close)(MfcRecordset *);
    void (MFC_THISCALL *move)(MfcRecordset *, LONG, int);
    void (MFC_THISCALL *set_rowset_size)(MfcRecordset *, DWORD);
    void (MFC_THISCALL *check_rowset_error)(MfcRecordset *, int);
    void (MFC_THISCALL *add_new)(MfcRecordset *);
    void (MFC_THISCALL *edit)(MfcRecordset *);
    BOOL (MFC_THISCALL *update)(MfcRecordset *);
    void (MFC_THISCALL *delete_record)(MfcRecordset *);
    BOOL (MFC_THISCALL *requery)(MfcRecordset *);
    MfcString *(MFC_THISCALL *get_default_connect)(MfcRecordset *, MfcString *);
    MfcString *(MFC_THISCALL *get_default_sql)(MfcRecordset *, MfcString *);
    void (MFC_THISCALL *on_set_options)(MfcRecordset *, SQLHSTMT);
    void (MFC_THISCALL *on_set_update_options)(MfcRecordset *, SQLHSTMT);
    void (MFC_THISCALL *do_field_exchange)(MfcRecordset *, MfcFieldExchange *);
    void (MFC_THISCALL *do_bulk_field_exchange)(MfcRecordset *, MfcFieldExchange *);
    BOOL (MFC_THISCALL *check)(const MfcRecordset *, int);
    void (MFC_THISCALL *set_rowset_currency_status)(MfcRecordset *, int, int, LONG, DWORD);
    void (MFC_THISCALL *pre_bind_fields)(MfcRecordset *);
    void (MFC_THISCALL *throw_db_exception)(MfcRecordset *, int, SQLHSTMT);
    LONG (MFC_THISCALL *get_lb_fetch_size)(MfcRecordset *, LONG);
    LONG (MFC_THISCALL *get_lb_realloc_size)(MfcRecordset *, LONG);
} MfcRecordsetVtable;

struct MfcRecordset {
    const MfcRecordsetVtable *vtable;
    SQLHSTMT hstmt;
    MfcDatabase *database;
    MfcString filter, sort;
    UINT fields, params;
    BOOL check_cache_for_dirty_fields, rebind_params, long_binary_columns, use_update_sql;
    DWORD options;
    SQLSMALLINT result_columns;
    BOOL use_odbc_cursor_lib;
    MfcODBCFieldInfo *odbc_field_infos;
    MfcFieldInfo *field_infos;
    MfcMap field_index_map, param_index_map;
    void **field_proxy, **param_proxy;
    UINT proxy_fields, proxy_params;
    UINT open_type, default_type;
    LONG open;
    UINT edit_mode;
    BOOL eof_seen;
    LONG record_count, current_record;
    MfcString cursor_name;
    BOOL lock_mode;
    DWORD driver_concurrency, concurrency;
    SQLUSMALLINT *row_status;
    DWORD rows_fetched;
    SQLHSTMT hstmt_update;
    BOOL recordset_db, bof, eof, updatable, appendable;
    MfcString sql, update_sql, table_name;
    BOOL scrollable, deleted;
    int fields_bound;
    BYTE *field_flags, *param_flags;
    LONG_PTR *param_length;
    DWORD initial_get_data_len, rowset_size, allocated_rowset_size;
    MfcString requery_sql, requery_filter, requery_sort;
};

_Static_assert(sizeof(MfcODBCFieldInfo) == 16 && offsetof(MfcODBCFieldInfo, precision) == 8 &&
               offsetof(MfcODBCFieldInfo, nullability) == 14, "x86 CODBCFieldInfo");
_Static_assert(sizeof(MfcFieldInfo) == 16 && offsetof(MfcFieldInfo, data_type) == 8, "x86 CFieldInfo");
_Static_assert(sizeof(MfcFieldExchange) == 56 && offsetof(MfcFieldExchange, pv_field) == 24 &&
               offsetof(MfcFieldExchange, hstmt) == 44, "x86 CFieldExchange");
_Static_assert(sizeof(MfcRecordsetVtable) == 27 * 4, "CRecordset vtable");
_Static_assert(sizeof(MfcRecordset) == 272 && offsetof(MfcRecordset, result_columns) == 48 &&
               offsetof(MfcRecordset, field_index_map) == 64 && offsetof(MfcRecordset, param_index_map) == 92 &&
               offsetof(MfcRecordset, open_type) == 136 && offsetof(MfcRecordset, cursor_name) == 164 &&
               offsetof(MfcRecordset, hstmt_update) == 188 && offsetof(MfcRecordset, sql) == 212 &&
               offsetof(MfcRecordset, fields_bound) == 232 && offsetof(MfcRecordset, rowset_size) == 252 &&
               offsetof(MfcRecordset, requery_sort) == 268, "x86 CRecordset");

static const MfcRecordsetVtable recordset_vtable;

// ---- 小工具 ----

static const WCHAR *rs_find(const WCHAR *haystack, const WCHAR *needle) {
    for (; *haystack; ++haystack) {
        int index = 0;
        while (needle[index] && haystack[index] == needle[index])
            ++index;
        if (!needle[index])
            return haystack;
    }
    return NULL;
}

static BOOL rs_text_contains(const MfcString *text, const WCHAR *needle) {
    return rs_find(text->characters, needle) != NULL;
}

// CString 的 == 比較：逐字元、區分大小寫。
static BOOL rs_text_equal(const WCHAR *left, const WCHAR *right) {
    while (*left && *left == *right)
        ++left, ++right;
    return *left == *right;
}

static void rs_set_text(MfcString *string, const WCHAR *text) {
    string_set(string, text, text ? string_length(text, string_wide) : 0, string_wide);
}

static BOOL rs_check(const MfcRecordset *recordset, SQLRETURN rc) { return recordset->vtable->check(recordset, rc); }

static void __attribute__((noreturn)) rs_throw(MfcRecordset *recordset, SQLRETURN rc, SQLHSTMT statement) {
    recordset->vtable->throw_db_exception(recordset, rc, statement);
    AfxThrowDBException(rc, recordset->database, statement ? statement : recordset->hstmt);
}

static MfcDatabase *rs_database(MfcRecordset *recordset) {
    if (!recordset->database)
        AfxThrowInvalidArgException();
    return recordset->database;
}

// 依操作建立 CFieldExchange，交給 DoFieldExchange（或多列繫結的 DoBulkFieldExchange）。
MfcFieldExchange *MFC_THISCALL MfcFieldExchangeConstruct(MfcFieldExchange *, UINT, MfcRecordset *, void *);
BOOL MFC_THISCALL MfcRecordsetCheck(const MfcRecordset *recordset, int code);

static void rs_exchange(MfcRecordset *recordset, MfcFieldExchange *exchange, BOOL bulk) {
    if (bulk)
        recordset->vtable->do_bulk_field_exchange(recordset, exchange);
    else
        recordset->vtable->do_field_exchange(recordset, exchange);
}

static BOOL rs_is_multi_row(const MfcRecordset *recordset) { return (recordset->options & rs_multi_row) != 0; }

// ---- CFieldExchange ----

MfcFieldExchange *MFC_THISCALL MfcFieldExchangeConstruct(MfcFieldExchange *exchange, UINT operation,
                                                         MfcRecordset *recordset, void *field) {
    if (!recordset || !recordset->hstmt)
        AfxThrowInvalidArgException();
    memset(exchange, 0, sizeof(*exchange));
    exchange->operation = operation;
    exchange->recordset = recordset;
    exchange->field_type = (UINT)-1;
    exchange->pv_field = field;
    exchange->lb_fetch_size = exchange->lb_realloc_size = 0x10000;
    return exchange;
}

// ---- 建構、解構 ----

static void rs_insert_into_database(MfcRecordset *recordset) {
    AfxLockGlobals(mfc_lock_odbc);
    MfcObListAddHead(&recordset->database->recordsets, recordset);
    AfxUnlockGlobals(mfc_lock_odbc);
}

static void rs_remove_from_database(MfcRecordset *recordset) {
    if (!recordset->database)
        return;
    AfxLockGlobals(mfc_lock_odbc);
    POSITION at = MfcObListFind(&recordset->database->recordsets, recordset, NULL);
    if (at)
        MfcObListRemoveAt(&recordset->database->recordsets, at);
    AfxUnlockGlobals(mfc_lock_odbc);
}

// CDatabase::Close 用：關閉（虛擬）後確保已離開連線清單，並切斷對連線的參照。
static void recordset_close_call(void *context) {
    MfcRecordset *recordset = context;
    recordset->vtable->close(recordset);
}

static void recordset_close_virtual(MfcRecordset *recordset) {
    MfcException *exception = mfc_call_guarded(recordset_close_call, recordset, NULL);
    if (exception)
        MfcExceptionDelete(exception);
}

static void recordset_forget_database(MfcRecordset *recordset) {
    rs_remove_from_database(recordset);
    recordset->database = NULL;
}

MfcRecordset *MFC_THISCALL MfcRecordsetConstruct(MfcRecordset *recordset, MfcDatabase *database) {
    memset(recordset, 0, sizeof(*recordset));
    recordset->vtable = &recordset_vtable;
    MfcStringInit(&recordset->filter);
    MfcStringInit(&recordset->sort);
    MfcMapPtrToPtrConstruct(&recordset->field_index_map, 10);
    MfcMapPtrToPtrConstruct(&recordset->param_index_map, 10);
    MfcStringInit(&recordset->cursor_name);
    MfcStringInit(&recordset->sql);
    MfcStringInit(&recordset->update_sql);
    MfcStringInit(&recordset->table_name);
    MfcStringInit(&recordset->requery_sql);
    MfcStringInit(&recordset->requery_filter);
    MfcStringInit(&recordset->requery_sort);
    recordset->database = database;
    recordset->open_type = recordset->default_type = rs_snapshot;
    recordset->open = -1;
    recordset->result_columns = -1;
    recordset->rowset_size = 25;
    recordset->check_cache_for_dirty_fields = TRUE;
    recordset->current_record = -2;
    if (database && database->hdbc) {
        SQLHSTMT statement = SQL_NULL_HSTMT;
        const SQLRETURN rc = SQLAllocStmt(database->hdbc, &statement);
        // 原版在建構式內擲出 CDBException 後自行攔下刪除：配置失敗只留下空的陳述式控制代碼。
        if (MfcRecordsetCheck(recordset, rc) && statement) {
            recordset->hstmt = statement;
            rs_insert_into_database(recordset);
        }
    }
    return recordset;
}

void MFC_THISCALL MfcRecordsetClose(MfcRecordset *recordset);

static void recordset_destruct_call(void *context) {
    MfcRecordset *recordset = context;
    if (recordset->hstmt)
        MfcRecordsetClose(recordset);
    if (recordset->recordset_db && recordset->database)
        object_release(recordset->database);
}

void MFC_THISCALL MfcRecordsetDestruct(MfcRecordset *recordset) {
    recordset->vtable = &recordset_vtable;
    MfcException *exception = mfc_call_guarded(recordset_destruct_call, recordset, NULL);
    if (exception)
        MfcExceptionDelete(exception);
    recordset->database = NULL;
    MfcStringDestroy(&recordset->requery_sort);
    MfcStringDestroy(&recordset->requery_filter);
    MfcStringDestroy(&recordset->requery_sql);
    MfcStringDestroy(&recordset->table_name);
    MfcStringDestroy(&recordset->update_sql);
    MfcStringDestroy(&recordset->sql);
    MfcStringDestroy(&recordset->cursor_name);
    MfcScalarMapDestruct(&recordset->param_index_map);
    MfcScalarMapDestruct(&recordset->field_index_map);
    MfcStringDestroy(&recordset->sort);
    MfcStringDestroy(&recordset->filter);
}

static void *MFC_THISCALL recordset_destroy(MfcRecordset *recordset, UINT flags) {
    return object_delete(recordset, flags, (MfcObjectDestructor)MfcRecordsetDestruct, sizeof(*recordset));
}

// ---- 簡單虛擬函式 ----

BOOL MFC_THISCALL MfcRecordsetCheck(const MfcRecordset *recordset, int code) {
    (void)recordset;
    const SQLRETURN rc = (SQLRETURN)code;
    return rc == SQL_SUCCESS || rc == SQL_SUCCESS_WITH_INFO || rc == SQL_NEED_DATA || rc == SQL_NO_DATA;
}

void MFC_THISCALL MfcRecordsetThrowDBException(MfcRecordset *recordset, int code, SQLHSTMT statement) {
    AfxThrowDBException((SQLRETURN)code, recordset->database, statement ? statement : recordset->hstmt);
}

MfcString *MFC_THISCALL MfcRecordsetGetDefaultConnect(MfcRecordset *recordset, MfcString *result) {
    (void)recordset;
    string_init_text(result, L"ODBC;");
    return result;
}

// 預設 SQL 與相同碼型的成員（CDaoRecordset 預設名稱、屬性格提示）：回傳空字串。
MfcString *MFC_THISCALL MfcObjectEmptyStringResult(void *object, MfcString *result) {
    (void)object;
    MfcStringInit(result);
    return result;
}

LONG MFC_THISCALL MfcRecordsetGetLBSize(MfcRecordset *recordset, LONG size) {
    (void)recordset;
    return size * 2;
}

// ---- 欄位與參數狀態 ----

static BYTE *rs_field_flag(const MfcRecordset *recordset, DWORD field) {
    if (field > INT_MAX || field >= recordset->fields || !recordset->field_flags)
        AfxThrowUserException();
    return &recordset->field_flags[field];
}

static BYTE *rs_param_flag(const MfcRecordset *recordset, DWORD param) {
    if (param > INT_MAX || param >= recordset->params || !recordset->param_flags)
        AfxThrowUserException();
    return &recordset->param_flags[param];
}

void MFC_THISCALL MfcRecordsetSetDirtyFieldStatus(MfcRecordset *recordset, DWORD field) {
    *rs_field_flag(recordset, field) |= RS_FIELD_DIRTY;
}
void MFC_THISCALL MfcRecordsetClearDirtyFieldStatus(MfcRecordset *recordset, DWORD field) {
    *rs_field_flag(recordset, field) &= (BYTE)~RS_FIELD_DIRTY;
}
BOOL MFC_THISCALL MfcRecordsetIsFieldStatusDirty(const MfcRecordset *recordset, DWORD field) {
    return (*rs_field_flag(recordset, field) & RS_FIELD_DIRTY) != 0;
}
void MFC_THISCALL MfcRecordsetSetNullFieldStatus(MfcRecordset *recordset, DWORD field) {
    *rs_field_flag(recordset, field) |= RS_FIELD_NULL;
}
void MFC_THISCALL MfcRecordsetClearNullFieldStatus(MfcRecordset *recordset, DWORD field) {
    *rs_field_flag(recordset, field) &= (BYTE)~RS_FIELD_NULL;
}
BOOL MFC_THISCALL MfcRecordsetIsFieldStatusNull(const MfcRecordset *recordset, DWORD field) {
    return (*rs_field_flag(recordset, field) & RS_FIELD_NULL) != 0;
}
void MFC_THISCALL MfcRecordsetSetNullParamStatus(MfcRecordset *recordset, DWORD param) {
    *rs_param_flag(recordset, param) |= RS_FIELD_NULL;
}
void MFC_THISCALL MfcRecordsetClearNullParamStatus(MfcRecordset *recordset, DWORD param) {
    *rs_param_flag(recordset, param) &= (BYTE)~RS_FIELD_NULL;
}
BOOL MFC_THISCALL MfcRecordsetIsParamStatusNull(const MfcRecordset *recordset, DWORD param) {
    return (*rs_param_flag(recordset, param) & RS_FIELD_NULL) != 0;
}
BYTE MFC_THISCALL MfcRecordsetGetFieldStatus(MfcRecordset *recordset, DWORD field) {
    return *rs_field_flag(recordset, field);
}
void MFC_THISCALL MfcRecordsetSetFieldStatus(MfcRecordset *recordset, DWORD field, int status) {
    *rs_field_flag(recordset, field) |= (BYTE)status;
}
void MFC_THISCALL MfcRecordsetClearFieldStatus(MfcRecordset *recordset) {
    if (recordset->fields && recordset->field_flags)
        memset(recordset->field_flags, 0, recordset->fields);
}

// RFX 函式登錄的欄位／參數位址 → 從 1 起算的序號；未登錄回 -1。
int MFC_THISCALL MfcRecordsetGetBoundFieldIndex(MfcRecordset *recordset, void *value) {
    void *index = NULL;
    return MfcPointerMapLookup(&recordset->field_index_map, value, &index) ? (int)(INT_PTR)index : -1;
}

int MFC_THISCALL MfcRecordsetGetBoundParamIndex(MfcRecordset *recordset, void *value) {
    void *index = NULL;
    return MfcPointerMapLookup(&recordset->param_index_map, value, &index) ? (int)(INT_PTR)index : -1;
}

LONG_PTR *MFC_THISCALL MfcRecordsetGetFieldLengthBuffer(MfcRecordset *recordset, DWORD index, int type) {
    if (type == 0) {
        if (index > INT_MAX || index >= recordset->fields || !recordset->field_infos)
            AfxThrowUserException();
        return &recordset->field_infos[index].length;
    }
    if (index > INT_MAX || index >= recordset->params || !recordset->param_length)
        AfxThrowUserException();
    return &recordset->param_length[index];
}

BOOL MFC_THISCALL MfcRecordsetIsFieldNullable(const MfcRecordset *recordset, DWORD field) {
    if (field > INT_MAX || (int)field >= recordset->result_columns)
        AfxThrowUserException();
    return recordset->odbc_field_infos[field].nullability != SQL_NO_NULLS;
}

BOOL MFC_THISCALL MfcRecordsetIsFieldNullableValue(MfcRecordset *recordset, void *value) {
    if (!value)
        return FALSE;
    const int index = MfcRecordsetGetBoundFieldIndex(recordset, value) - 1;
    if (index < 0)
        rs_throw(recordset, AFX_SQL_ERROR_FIELD_NOT_FOUND, NULL);
    return MfcRecordsetIsFieldNullable(recordset, (DWORD)index);
}

// ---- 欄位交換包裝 ----

static void rs_field_exchange(MfcRecordset *recordset, UINT operation, SQLHSTMT statement) {
    MfcFieldExchange exchange;
    MfcFieldExchangeConstruct(&exchange, operation, recordset, NULL);
    exchange.hstmt = statement;
    rs_exchange(recordset, &exchange, FALSE);
}

void MFC_THISCALL MfcRecordsetStoreFields(MfcRecordset *recordset) {
    rs_field_exchange(recordset, fx_store, NULL);
}

void MFC_THISCALL MfcRecordsetLoadFields(MfcRecordset *recordset) {
    MfcRecordsetClearFieldStatus(recordset);
    rs_field_exchange(recordset, fx_load, NULL);
}

void MFC_THISCALL MfcRecordsetMarkForAddNew(MfcRecordset *recordset) {
    rs_field_exchange(recordset, fx_mark_add_new, NULL);
}

void MFC_THISCALL MfcRecordsetMarkForUpdate(MfcRecordset *recordset) {
    rs_field_exchange(recordset, fx_mark_update, NULL);
}

void MFC_THISCALL MfcRecordsetAllocDataCache(MfcRecordset *recordset) {
    rs_field_exchange(recordset, fx_alloc_cache, NULL);
}

void MFC_THISCALL MfcRecordsetFixups(MfcRecordset *recordset) {
    rs_field_exchange(recordset, fx_fixup, recordset->hstmt);
}

void MFC_THISCALL MfcRecordsetBindFieldsForUpdate(MfcRecordset *recordset) {
    if (recordset->edit_mode == rs_edit || recordset->edit_mode == rs_add_new)
        rs_field_exchange(recordset, fx_bind_for_update, recordset->hstmt);
}

void MFC_THISCALL MfcRecordsetUnbindFieldsForUpdate(MfcRecordset *recordset) {
    if (recordset->edit_mode == rs_edit || recordset->edit_mode == rs_add_new)
        rs_field_exchange(recordset, fx_unbind_for_update, recordset->hstmt);
}

void MFC_THISCALL MfcRecordsetRebindParams(MfcRecordset *recordset, SQLHSTMT statement) {
    if (recordset->rebind_params)
        rs_field_exchange(recordset, fx_rebind_param, statement);
}

UINT MFC_THISCALL MfcRecordsetBindParams(MfcRecordset *recordset, SQLHSTMT statement) {
    MfcFieldExchange exchange;
    MfcFieldExchangeConstruct(&exchange, fx_bind_param, recordset, NULL);
    exchange.hstmt = statement;
    rs_exchange(recordset, &exchange, FALSE);
    return exchange.params;
}

UINT MFC_THISCALL MfcRecordsetBindFieldsToColumns(MfcRecordset *recordset) {
    MfcFieldExchange exchange;
    MfcFieldExchangeConstruct(&exchange, fx_bind_column, recordset, NULL);
    exchange.hstmt = recordset->hstmt;
    rs_exchange(recordset, &exchange, rs_is_multi_row(recordset));
    return exchange.fields;
}

UINT MFC_THISCALL MfcRecordsetAppendNames(MfcRecordset *recordset, MfcString *text, const WCHAR *separator) {
    MfcFieldExchange exchange;
    MfcFieldExchangeConstruct(&exchange, fx_name, recordset, NULL);
    exchange.string = text;
    exchange.separator = separator;
    rs_exchange(recordset, &exchange, rs_is_multi_row(recordset));
    return exchange.fields;
}

UINT MFC_THISCALL MfcRecordsetAppendValues(MfcRecordset *recordset, SQLHSTMT statement, MfcString *text,
                                          const WCHAR *separator) {
    MfcFieldExchange exchange;
    MfcFieldExchangeConstruct(&exchange, fx_value, recordset, NULL);
    exchange.string = text;
    exchange.separator = separator;
    exchange.hstmt = statement;
    rs_exchange(recordset, &exchange, FALSE);
    return exchange.fields;
}

UINT MFC_THISCALL MfcRecordsetAppendNamesValues(MfcRecordset *recordset, SQLHSTMT statement, MfcString *text,
                                               const WCHAR *separator) {
    if (!recordset || !text || !separator || !recordset->hstmt || !statement)
        AfxThrowInvalidArgException();
    MfcFieldExchange exchange;
    MfcFieldExchangeConstruct(&exchange, fx_name_value, recordset, NULL);
    exchange.string = text;
    exchange.separator = separator;
    exchange.hstmt = statement;
    rs_exchange(recordset, &exchange, FALSE);
    return exchange.fields;
}

// pv 是參數 → 改參數的 NULL 旗標；否則交給 RFX（SetFieldNull 操作，pv 為 NULL 代表全部欄位）。
void MFC_THISCALL MfcRecordsetSetFieldNull(MfcRecordset *recordset, void *value, BOOL null) {
    if (value) {
        const int param = MfcRecordsetGetBoundParamIndex(recordset, value) - 1;
        if (param >= 0) {
            if (null)
                MfcRecordsetSetNullParamStatus(recordset, (DWORD)param);
            else
                MfcRecordsetClearNullParamStatus(recordset, (DWORD)param);
            return;
        }
    }
    if (!recordset->fields)
        return;
    MfcFieldExchange exchange;
    MfcFieldExchangeConstruct(&exchange, fx_set_null, recordset, value);
    exchange.field_found = 0;
    exchange.field = null;
    rs_exchange(recordset, &exchange, FALSE);
}

void MFC_THISCALL MfcRecordsetSetFieldDirty(MfcRecordset *recordset, void *value, BOOL dirty) {
    int first = 0, last = (int)recordset->fields - 1;
    if (value) {
        first = last = MfcRecordsetGetBoundFieldIndex(recordset, value) - 1;
        if (first < 0)
            return;
    }
    for (int field = first; field <= last; ++field) {
        if (dirty)
            MfcRecordsetSetDirtyFieldStatus(recordset, (DWORD)field);
        else
            MfcRecordsetClearDirtyFieldStatus(recordset, (DWORD)field);
    }
}

BOOL MFC_THISCALL MfcRecordsetIsFieldDirty(MfcRecordset *recordset, void *value) {
    if (!recordset->fields || recordset->edit_mode == rs_no_mode)
        return FALSE;
    if (recordset->check_cache_for_dirty_fields) {
        if (recordset->edit_mode == rs_edit)
            MfcRecordsetMarkForUpdate(recordset);
        else
            MfcRecordsetMarkForAddNew(recordset);
    }
    int field = 0, last = (int)recordset->fields - 1;
    if (value)
        field = last = MfcRecordsetGetBoundFieldIndex(recordset, value) - 1;
    for (; field <= last; ++field)
        if (MfcRecordsetIsFieldStatusDirty(recordset, (DWORD)field))
            return TRUE;
    return FALSE;
}

BOOL MFC_THISCALL MfcRecordsetIsFieldNull(MfcRecordset *recordset, void *value) {
    if (!value) {
        for (UINT field = 0; field < recordset->fields; ++field)
            if (MfcRecordsetIsFieldStatusNull(recordset, field))
                return TRUE;
        return FALSE;
    }
    const int field = MfcRecordsetGetBoundFieldIndex(recordset, value) - 1;
    if (field < 0)
        rs_throw(recordset, AFX_SQL_ERROR_FIELD_NOT_FOUND, NULL);
    return MfcRecordsetIsFieldStatusNull(recordset, (DWORD)field);
}

BOOL MFC_THISCALL MfcRecordsetIsOpen(const MfcRecordset *recordset);
void MFC_THISCALL MfcRecordsetAllocStatusArrays(MfcRecordset *recordset);

void MFC_THISCALL MfcRecordsetSetParamNull(MfcRecordset *recordset, int param, BOOL null) {
    if (!MfcRecordsetIsOpen(recordset))
        MfcRecordsetAllocStatusArrays(recordset);
    if (null)
        MfcRecordsetSetNullParamStatus(recordset, (DWORD)param);
    else
        MfcRecordsetClearNullParamStatus(recordset, (DWORD)param);
}

// ---- 狀態陣列、資料快取、多列緩衝 ----

static void recordset_alloc_status_call(void *context) {
    MfcRecordset *recordset = context;
    if (recordset->fields) {
        if (!recordset->field_infos) {
            recordset->field_infos = mfc_allocate(sizeof(MfcFieldInfo) * recordset->fields);
            memset(recordset->field_infos, 0, sizeof(MfcFieldInfo) * recordset->fields);
        }
        recordset->field_flags = mfc_allocate(recordset->fields);
        memset(recordset->field_flags, 0, recordset->fields);
    }
    if (recordset->params) {
        recordset->param_flags = mfc_allocate(recordset->params);
        memset(recordset->param_flags, 0, recordset->params);
        recordset->param_length = mfc_allocate(sizeof(LONG_PTR) * recordset->params);
        memset(recordset->param_length, 0, sizeof(LONG_PTR) * recordset->params);
    }
}

void MFC_THISCALL MfcRecordsetAllocStatusArrays(MfcRecordset *recordset) {
    const void *info = NULL;
    MfcException *exception = mfc_call_guarded(recordset_alloc_status_call, recordset, &info);
    if (exception) {
        recordset->vtable->close(recordset);
        mfc_rethrow(exception, info);
    }
}

// RFX 依欄位型別配置的比較快取：值型別內嵌於指標欄位，其餘依型別釋放。
void MFC_THISCALL MfcRecordsetFreeDataCache(MfcRecordset *recordset) {
    for (UINT field = 0; field < recordset->fields; ++field) {
        MfcFieldInfo *info = &recordset->field_infos[field];
        switch (info->data_type) {
        case 1: case 2: case 3: case 4: case 6:
            break;
        case 7: case 8: case 15: case 16: case 18: case 19: case 22:
            MfcOperatorDelete(info->data_cache);
            break;
        case 9:
            object_release(info->data_cache);
            break;
        case 20: case 21:
            if (info->data_cache) {
                MfcStringDestroy(info->data_cache);
                MfcOperatorDelete(info->data_cache);
            }
            break;
        default:
            continue;
        }
        info->data_cache = NULL;
    }
}

void MFC_THISCALL MfcRecordsetFreeRowset(MfcRecordset *recordset) {
    MfcOperatorDelete(recordset->row_status);
    recordset->row_status = NULL;
    if ((recordset->options & (rs_multi_row | rs_user_buffers)) == rs_multi_row && recordset->allocated_rowset_size) {
        MfcFieldExchange exchange;
        MfcFieldExchangeConstruct(&exchange, fx_delete_rows, recordset, NULL);
        recordset->vtable->do_bulk_field_exchange(recordset, &exchange);
    }
    recordset->allocated_rowset_size = 0;
}

void MFC_THISCALL MfcRecordsetInitRecord(MfcRecordset *recordset);

void MFC_THISCALL MfcRecordsetSetRowsetSize(MfcRecordset *recordset, DWORD size) {
    if (!recordset || !size)
        AfxThrowInvalidArgException();
    if (!MfcRecordsetIsOpen(recordset)) {
        recordset->rowset_size = size;
        return;
    }
    if (!rs_is_multi_row(recordset))
        return;
    if (recordset->allocated_rowset_size && recordset->allocated_rowset_size >= size) {
        recordset->rowset_size = size;
    } else {
        MfcRecordsetFreeRowset(recordset);
        recordset->row_status = mfc_allocate(sizeof(SQLUSMALLINT) * size);
        if (!(recordset->options & rs_user_buffers)) {
            recordset->rowset_size = size;
            MfcFieldExchange exchange;
            MfcFieldExchangeConstruct(&exchange, fx_alloc_rows, recordset, NULL);
            recordset->vtable->do_bulk_field_exchange(recordset, &exchange);
            const int bound = recordset->fields_bound;
            recordset->fields_bound = 0;
            recordset->allocated_rowset_size = size;
            MfcRecordsetInitRecord(recordset);
            recordset->fields_bound = bound;
        }
    }
    SQLSetStmtAttrW(recordset->hstmt, SQL_ROWSET_SIZE, (SQLPOINTER)(uintptr_t)recordset->rowset_size, 0);
}

void MFC_THISCALL MfcRecordsetAllocRowset(MfcRecordset *recordset) {
    if (rs_is_multi_row(recordset)) {
        recordset->vtable->set_rowset_size(recordset, recordset->rowset_size);
    } else {
        recordset->row_status = mfc_allocate(sizeof(SQLUSMALLINT));
        recordset->rowset_size = 1;
    }
}

void MFC_THISCALL MfcRecordsetInitRecord(MfcRecordset *recordset) {
    if (!recordset->fields) {
        recordset->fields_bound = -1;
        return;
    }
    recordset->fields_bound = (int)MfcRecordsetBindFieldsToColumns(recordset);
    if (recordset->fields_bound > 0 && recordset->check_cache_for_dirty_fields)
        MfcRecordsetAllocDataCache(recordset);
}

// ---- SQL 文字分析 ----

// 在大寫複本中找 token（呼叫端給大寫）；落在字串常值或 [ ] 識別字內的命中略過，回傳原字串內的對應位置。
const WCHAR *WINAPI MfcRecordsetFindSQLToken(const WCHAR *sql, const WCHAR *token) {
    if (!sql || !token)
        AfxThrowInvalidArgException();
    const int length = string_length(sql, string_wide), token_length = string_length(token, string_wide);
    if (!token_length)
        return NULL;
    WCHAR *upper = mfc_allocate(((size_t)length + 1) * sizeof(WCHAR));
    memcpy(upper, sql, ((size_t)length + 1) * sizeof(WCHAR));
    if (length)
        CharUpperBuffW(upper, (DWORD)length);
    const WCHAR *result = NULL;
    for (const WCHAR *hit = rs_find(upper, token); hit; hit = rs_find(hit + token_length, token)) {
        BOOL literal = FALSE;
        int left = 0, right = 0;
        for (const WCHAR *at = upper; at < hit; ++at) {
            if (*at == '\'') {
                if (at[1] == '\'')
                    ++at;
                else
                    literal = !literal;
            } else if (!literal && *at == '[') {
                if (at[1] == '[')
                    ++at;
                else
                    ++left;
            } else if (!literal && *at == ']') {
                if (at[1] == ']')
                    ++at;
                else
                    ++right;
            }
        }
        if (!literal && left <= right) {
            result = sql + (hit - upper);
            break;
        }
    }
    MfcOperatorDelete(upper);
    return result;
}

BOOL WINAPI MfcRecordsetIsJoin(const WCHAR *sql) {
    return MfcRecordsetFindSQLToken(sql, L",") || MfcRecordsetFindSQLToken(sql, L" JOIN ");
}

// 單一資料表、沒有 GROUP BY／UNION／JOIN 的 SELECT 才可更新；同時記下資料表名稱。
BOOL MFC_THISCALL MfcRecordsetIsSelectQueryUpdatable(MfcRecordset *recordset, const WCHAR *sql) {
    if (!sql)
        AfxThrowInvalidArgException();
    MfcString copy;
    string_init_text(&copy, sql);
    const WCHAR *text = copy.characters;
    BOOL result = FALSE;
    const WCHAR *from = MfcRecordsetFindSQLToken(text, L" FROM ");
    if (from && !MfcRecordsetFindSQLToken(text, L" GROUP BY ") && !MfcRecordsetFindSQLToken(text, L" UNION ")) {
        const WCHAR *where = MfcRecordsetFindSQLToken(text, L" WHERE ");
        const WCHAR *order = MfcRecordsetFindSQLToken(text, L" ORDER BY ");
        const WCHAR *end = where && order ? (where < order ? where : order) : (where ? where : order);
        if (!end || end < from)
            end = text + string_length(text, string_wide);
        MfcString segment;
        MfcStringInit(&segment);
        string_set(&segment, from, (int)(end - from), string_wide);
        if (!MfcRecordsetIsJoin(segment.characters)) {
            const int length = db_string_length(&segment);
            string_set(&recordset->table_name, (const WCHAR *)segment.characters + 6, length - 6, string_wide);
            result = TRUE;
        }
        MfcStringDestroy(&segment);
    }
    MfcStringDestroy(&copy);
    return result;
}

BOOL MFC_THISCALL MfcRecordsetIsSQLUpdatable(MfcRecordset *recordset, const WCHAR *sql) {
    if (!sql)
        AfxThrowInvalidArgException();
    if (db_starts_with(sql, L"{CALL") || db_starts_with(sql, L"{"))
        return FALSE;
    return MfcRecordsetIsSelectQueryUpdatable(recordset, sql);
}

BOOL MFC_THISCALL MfcRecordsetIsRecordsetUpdatable(MfcRecordset *recordset) {
    if (!MfcRecordsetIsSQLUpdatable(recordset, recordset->sql.characters))
        return FALSE;
    if (recordset->long_binary_columns && !recordset->use_update_sql) {
        MfcDatabase *database = rs_database(recordset);
        if (database->update_options & AFX_SQL_GDBOUND)
            return TRUE;
        if (database->update_options & AFX_SQL_POSITIONEDSQL) {
            recordset->use_update_sql = TRUE;
            return TRUE;
        }
        return FALSE;
    }
    return TRUE;
}

// 只給資料表名稱時，用 RFX 欄位名稱組成 SELECT。
void MFC_THISCALL MfcRecordsetBuildSelectSQL(MfcRecordset *recordset) {
    const WCHAR *sql = recordset->sql.characters;
    if (db_starts_with(sql, L"{CALL") || db_starts_with(sql, L"{") || db_starts_with(sql, L"SELECT"))
        return;
    MfcString table;
    string_init_text(&table, sql);
    rs_set_text(&recordset->sql, L"SELECT ");
    MfcRecordsetSetFieldDirty(recordset, NULL, TRUE);
    if (!MfcRecordsetAppendNames(recordset, &recordset->sql, L",")) {
        MfcStringDestroy(&table);
        rs_throw(recordset, AFX_SQL_ERROR_EMPTY_COLUMN_LIST, NULL);
    }
    string_set_at(&recordset->sql, db_string_length(&recordset->sql) - 1, ' ', string_wide);
    db_append(&recordset->sql, L" FROM ");
    db_append(&recordset->sql, table.characters);
    MfcStringDestroy(&table);
}

void MFC_THISCALL MfcRecordsetAppendFilterAndSortSQL(MfcRecordset *recordset) {
    if (db_string_length(&recordset->filter)) {
        db_append(&recordset->sql, L" WHERE ");
        db_append(&recordset->sql, recordset->filter.characters);
    }
    if (db_string_length(&recordset->sort)) {
        db_append(&recordset->sql, L" ORDER BY ");
        db_append(&recordset->sql, recordset->sort.characters);
    }
}

static void rs_replace_brackets(MfcRecordset *recordset, MfcString *text) {
    WCHAR *buffer = string_prepare(text, 0, string_wide);
    MfcDatabaseReplaceBrackets(rs_database(recordset), buffer);
    string_release_buffer(text, -1, string_wide);
}

void MFC_THISCALL MfcRecordsetBuildSQL(MfcRecordset *recordset, const WCHAR *sql) {
    if (!sql) {
        MfcString defaults;
        recordset->vtable->get_default_sql(recordset, &defaults);
        string_assign(&recordset->sql, &defaults, string_wide);
        MfcStringDestroy(&defaults);
    } else {
        rs_set_text(&recordset->sql, sql);
    }
    if (recordset->params)
        MfcRecordsetBindParams(recordset, recordset->hstmt);
    MfcRecordsetBuildSelectSQL(recordset);
    MfcRecordsetAppendFilterAndSortSQL(recordset);
    if ((recordset->updatable || recordset->appendable) && !MfcRecordsetIsRecordsetUpdatable(recordset))
        recordset->updatable = recordset->appendable = FALSE;
    if (recordset->updatable && recordset->use_update_sql && rs_database(recordset)->add_for_update)
        db_append(&recordset->sql, L" FOR UPDATE OF ");
    rs_replace_brackets(recordset, &recordset->sql);
}

// ---- 開啟前的驅動能力核對與陳述式選項 ----

void MFC_THISCALL MfcRecordsetVerifyDriverBehavior(MfcRecordset *recordset) {
    MfcDatabase *database = rs_database(recordset);
    SQLUSMALLINT supported = SQL_FALSE;
    SQLRETURN rc = SQLGetFunctions(database->hdbc, SQL_API_SQLEXTENDEDFETCH, &supported);
    if (!rs_check(recordset, rc))
        rs_throw(recordset, rc, NULL);
    recordset->scrollable = supported != SQL_FALSE;
    if (!recordset->scrollable) {
        recordset->updatable = FALSE;
        return;
    }
    WCHAR version[16] = {0};
    SQLSMALLINT length = 0;
    rc = SQLGetInfoW(database->hdbc, SQL_ODBC_VER, version, sizeof(version), &length);
    if (!rs_check(recordset, rc))
        rs_throw(recordset, rc, NULL);
    if (version[0] == '0' && version[1] < '2')
        rs_throw(recordset, AFX_SQL_ERROR_ODBC_V2_REQUIRED, NULL);
}

DWORD MFC_THISCALL MfcRecordsetVerifyCursorSupport(MfcRecordset *recordset) {
    SQLUINTEGER options = 0;
    SQLSMALLINT length = 0;
    const SQLRETURN rc = SQLGetInfoW(rs_database(recordset)->hdbc, SQL_SCROLL_OPTIONS, &options, sizeof(options),
                                     &length);
    if (!rs_check(recordset, rc))
        rs_throw(recordset, rc, NULL);
    if (recordset->open_type == rs_dynaset) {
        if (!(options & SQL_SO_KEYSET_DRIVEN))
            rs_throw(recordset, AFX_SQL_ERROR_DYNASET_NOT_SUPPORTED, NULL);
        return SQL_CURSOR_KEYSET_DRIVEN;
    }
    if (recordset->open_type == rs_snapshot) {
        if (!(options & SQL_SO_STATIC))
            rs_throw(recordset, AFX_SQL_ERROR_SNAPSHOT_NOT_SUPPORTED, NULL);
        return SQL_CURSOR_STATIC;
    }
    if (!(options & SQL_SO_DYNAMIC))
        rs_throw(recordset, AFX_SQL_ERROR_DYNAMIC_CURSOR_NOT_SUPPORTED, NULL);
    return SQL_CURSOR_DYNAMIC;
}

void MFC_THISCALL MfcRecordsetSetUpdateMethod(MfcRecordset *recordset) {
    MfcDatabase *database = rs_database(recordset);
    if (database->update_options & AFX_SQL_SETPOSUPDATES)
        recordset->use_update_sql = FALSE;
    else if (database->update_options & AFX_SQL_POSITIONEDSQL)
        recordset->use_update_sql = TRUE;
    else
        recordset->updatable = FALSE;
}

void MFC_THISCALL MfcRecordsetSetConcurrencyAndCursorType(MfcRecordset *recordset, SQLHSTMT statement,
                                                         DWORD cursor_type) {
    MfcDatabase *database = rs_database(recordset);
    recordset->concurrency = SQL_CONCUR_READ_ONLY;
    if ((recordset->updatable || recordset->appendable) && database->updatable) {
        SQLSMALLINT length = 0;
        const SQLRETURN rc = SQLGetInfoW(database->hdbc, SQL_SCROLL_CONCURRENCY, &recordset->driver_concurrency,
                                         sizeof(recordset->driver_concurrency), &length);
        if (!rs_check(recordset, rc))
            rs_throw(recordset, rc, NULL);
        const DWORD driver = recordset->driver_concurrency;
        if (recordset->lock_mode == rs_optimistic) {
            if (driver & SQL_SCCO_OPT_ROWVER)
                recordset->concurrency = SQL_CONCUR_ROWVER;
            else if (driver & SQL_SCCO_OPT_VALUES)
                recordset->concurrency = SQL_CONCUR_VALUES;
            else if (driver & SQL_SCCO_LOCK)
                recordset->concurrency = SQL_CONCUR_LOCK;
        } else if (driver & SQL_SCCO_LOCK) {
            recordset->concurrency = SQL_CONCUR_LOCK;
        }
    }
    SQLRETURN rc = SQLSetStmtAttrW(statement, SQL_ATTR_CURSOR_TYPE, (SQLPOINTER)(uintptr_t)cursor_type, 0);
    if (!rs_check(recordset, rc))
        rs_throw(recordset, rc, NULL);
    rc = SQLSetStmtAttrW(statement, SQL_ATTR_CONCURRENCY, (SQLPOINTER)(uintptr_t)recordset->concurrency, 0);
    if (!rs_check(recordset, rc))
        rs_throw(recordset, rc, NULL);
}

void MFC_THISCALL MfcRecordsetEnableBookmarks(MfcRecordset *recordset) {
    if (!(recordset->options & rs_use_bookmarks))
        return;
    if (!(rs_database(recordset)->bookmark_attributes & SQL_BP_SCROLL))
        return;
    const SQLRETURN rc = SQLSetStmtAttrW(recordset->hstmt, SQL_ATTR_USE_BOOKMARKS, (SQLPOINTER)SQL_UB_ON, 0);
    if (!rs_check(recordset, rc))
        rs_throw(recordset, rc, NULL);
}

void MFC_THISCALL MfcRecordsetOnSetOptions(MfcRecordset *recordset, SQLHSTMT statement) {
    MfcDatabase *database = rs_database(recordset);
    database->vtable->on_set_options(database, statement);
    if (recordset->open_type == rs_forward_only && !(recordset->options & rs_extended_fetch))
        return;
    MfcRecordsetEnableBookmarks(recordset);
    if (recordset->open_type == rs_forward_only)
        return;
    MfcRecordsetVerifyDriverBehavior(recordset);
    const DWORD cursor_type = MfcRecordsetVerifyCursorSupport(recordset);
    MfcRecordsetSetUpdateMethod(recordset);
    MfcRecordsetSetConcurrencyAndCursorType(recordset, statement, cursor_type);
}

void MFC_THISCALL MfcRecordsetSetLockingMode(MfcRecordset *recordset, UINT mode) {
    if (mode == rs_pessimistic) {
        SQLUINTEGER locks = 0;
        SQLSMALLINT length = 0;
        const SQLRETURN rc = SQLGetInfoW(rs_database(recordset)->hdbc, SQL_LOCK_TYPES, &locks, sizeof(locks), &length);
        if (!rs_check(recordset, rc) || !(locks & SQL_LCK_EXCLUSIVE))
            rs_throw(recordset, AFX_SQL_ERROR_LOCK_MODE_NOT_SUPPORTED, NULL);
    }
    recordset->lock_mode = (BOOL)mode;
}

// ---- 開啟流程 ----

void MFC_THISCALL MfcRecordsetSetState(MfcRecordset *recordset, int type, const WCHAR *sql, DWORD options) {
    recordset->open_type = type == -1 ? recordset->default_type : (UINT)type;
    recordset->appendable = (options & (rs_read_only | rs_append_only)) != rs_read_only;
    recordset->updatable = (options & (rs_read_only | rs_append_only)) == 0;
    if (options & (rs_no_dirty_check | rs_multi_row))
        recordset->check_cache_for_dirty_fields = FALSE;
    if (recordset->open_type == rs_forward_only && !(options & rs_read_only)) {
        options |= rs_read_only;
        if (options & rs_multi_row)
            options |= rs_extended_fetch;
    }
    recordset->options = options;
    rs_set_text(&recordset->requery_sql, sql);
    string_assign(&recordset->requery_filter, &recordset->filter, string_wide);
    string_assign(&recordset->requery_sort, &recordset->sort, string_wide);
}

typedef struct RecordsetAllocCall {
    MfcRecordset *recordset;
    MfcString connect;
    BOOL result;
} RecordsetAllocCall;

static void recordset_alloc_hstmt_call(void *context) {
    RecordsetAllocCall *call = context;
    MfcRecordset *recordset = call->recordset;
    if (!recordset->database) {
        recordset->database = MfcDatabaseConstruct(mfc_allocate(sizeof(MfcDatabase)));
        recordset->recordset_db = TRUE;
    }
    MfcDatabase *database = recordset->database;
    if (!database->hdbc) {
        MfcString connect;
        recordset->vtable->get_default_connect(recordset, &connect);
        string_assign(&call->connect, &connect, string_wide);
        MfcStringDestroy(&connect);
        BOOL cursor_lib = recordset->use_odbc_cursor_lib;
        if (recordset->open_type == rs_snapshot && !(recordset->options & rs_read_only))
            cursor_lib = TRUE;
        BOOL opened = database->vtable->open(database, L"", FALSE, FALSE, call->connect.characters, cursor_lib);
        if (opened && recordset->open_type == rs_snapshot && !cursor_lib) {
            // 驅動沒有靜態游標時改經 ODBC 游標程式庫重新連線。
            SQLUINTEGER scroll = 0;
            SQLSMALLINT length = 0;
            const SQLRETURN rc = SQLGetInfoW(database->hdbc, SQL_SCROLL_OPTIONS, &scroll, sizeof(scroll), &length);
            if (!rs_check(recordset, rc))
                rs_throw(recordset, rc, NULL);
            if (!(scroll & SQL_SO_STATIC)) {
                database->vtable->close(database);
                opened = database->vtable->open(database, L"", FALSE, FALSE, call->connect.characters, TRUE);
            }
        }
        if (!opened)
            return;
    }
    SQLHSTMT statement = SQL_NULL_HSTMT;
    const SQLRETURN rc = SQLAllocStmt(database->hdbc, &statement);
    if (!rs_check(recordset, rc))
        rs_throw(recordset, SQL_INVALID_HANDLE, NULL);
    recordset->hstmt = statement;
    rs_insert_into_database(recordset);
    call->result = TRUE;
}

BOOL MFC_THISCALL MfcRecordsetAllocHstmt(MfcRecordset *recordset) {
    if (recordset->hstmt)
        return TRUE;
    RecordsetAllocCall call = {.recordset = recordset};
    MfcStringInit(&call.connect);
    const void *info = NULL;
    MfcException *exception = mfc_call_guarded(recordset_alloc_hstmt_call, &call, &info);
    MfcStringDestroy(&call.connect);
    if (exception) {
        if (recordset->recordset_db && recordset->database) {
            object_release(recordset->database);
            recordset->database = NULL;
        }
        mfc_rethrow(exception, info);
    }
    return call.result;
}

static MfcDBException *rs_diagnostics(MfcRecordset *recordset, SQLRETURN rc, SQLHSTMT statement) {
    MfcDBException *exception = MfcDBExceptionConstruct(mfc_allocate(sizeof(*exception)), rc);
    db_exception_build(exception, recordset->database, statement, FALSE);
    return exception;
}

static void rs_delete_exception(MfcDBException *exception) {
    MfcExceptionDelete(&exception->base);
}

// 準備（或直接執行）陳述式；驅動不接受指定的並行控制（S1C00）時退回鎖定或唯讀再試。
void MFC_THISCALL MfcRecordsetPrepareAndExecute(MfcRecordset *recordset) {
    const BOOL direct = (recordset->options & rs_execute_direct) != 0;
    SQLRETURN rc;
    for (;;) {
        SQLWCHAR *sql = (SQLWCHAR *)recordset->sql.characters;
        rc = direct ? ODBC_RETRY(SQLExecDirectW(recordset->hstmt, sql, SQL_NTS))
                    : ODBC_RETRY(SQLPrepareW(recordset->hstmt, sql, SQL_NTS));
        if (rs_check(recordset, rc))
            break;
        MfcDBException *exception = rs_diagnostics(recordset, rc, recordset->hstmt);
        if (recordset->concurrency == SQL_CONCUR_READ_ONLY ||
            !rs_text_contains(&exception->state_native_origin, L"State:S1C00"))
            db_exception_throw_object(exception);
        rs_delete_exception(exception);
        if ((recordset->driver_concurrency & SQL_SCCO_LOCK) &&
            (recordset->concurrency == SQL_CONCUR_ROWVER || recordset->concurrency == SQL_CONCUR_VALUES)) {
            recordset->concurrency = SQL_CONCUR_LOCK;
        } else {
            recordset->concurrency = SQL_CONCUR_READ_ONLY;
            recordset->updatable = recordset->appendable = FALSE;
        }
        rc = SQLSetStmtAttrW(recordset->hstmt, SQL_ATTR_CONCURRENCY, (SQLPOINTER)(uintptr_t)recordset->concurrency, 0);
        if (!rs_check(recordset, rc))
            rs_throw(recordset, rc, NULL);
    }
    if (!direct) {
        rc = ODBC_RETRY(SQLExecute(recordset->hstmt));
        if (!rs_check(recordset, rc))
            rs_throw(recordset, rc, NULL);
    }
    recordset->open = 1;
    if (rc == SQL_SUCCESS_WITH_INFO) {
        SQLUINTEGER concurrency = 0;
        rc = ODBC_RETRY(SQLGetStmtAttrW(recordset->hstmt, SQL_ATTR_CONCURRENCY, &concurrency, SQL_IS_UINTEGER, NULL));
        if (!rs_check(recordset, rc))
            rs_throw(recordset, rc, NULL);
        if (concurrency == SQL_CONCUR_READ_ONLY)
            recordset->updatable = recordset->appendable = FALSE;
    }
}

// CODBCFieldInfo 陣列：new[]（元素個數前綴），逐欄 SQLDescribeColW。
void MFC_THISCALL MfcRecordsetAllocAndCacheFieldInfo(MfcRecordset *recordset) {
    recordset->result_columns = -1;
    SQLSMALLINT columns = 0;
    SQLRETURN rc = ODBC_RETRY(SQLNumResultCols(recordset->hstmt, &columns));
    if (!rs_check(recordset, rc))
        rs_throw(recordset, rc, NULL);
    recordset->result_columns = columns;
    if (columns <= 0)
        return;
    INT_PTR *block = mfc_allocate(sizeof(INT_PTR) + sizeof(MfcODBCFieldInfo) * (size_t)columns);
    *block = columns;
    MfcODBCFieldInfo *infos = (MfcODBCFieldInfo *)(block + 1);
    for (int column = 0; column < columns; ++column) {
        memset(&infos[column], 0, sizeof(*infos));
        MfcStringInit(&infos[column].name);
    }
    recordset->odbc_field_infos = infos;
    for (int column = 0; column < columns; ++column) {
        MfcODBCFieldInfo *info = &infos[column];
        WCHAR *name = string_prepare(&info->name, 256, string_wide);
        SQLSMALLINT length = 0;
        rc = ODBC_RETRY(SQLDescribeColW(recordset->hstmt, (SQLUSMALLINT)(column + 1), (SQLWCHAR *)name, 256, &length,
                                        &info->sql_type, &info->precision, &info->scale, &info->nullability));
        string_release_buffer(&info->name, length < 0 ? 0 : (length > 255 ? 255 : length), string_wide);
        if (!rs_check(recordset, rc))
            rs_throw(recordset, rc, NULL);
    }
}

static void rs_delete_field_infos(MfcRecordset *recordset) {
    if (!recordset->odbc_field_infos)
        return;
    INT_PTR *block = (INT_PTR *)recordset->odbc_field_infos - 1;
    for (INT_PTR column = *block; column-- > 0;)
        MfcStringDestroy(&recordset->odbc_field_infos[column].name);
    MfcOperatorDelete(block);
    recordset->odbc_field_infos = NULL;
}

typedef struct RecordsetOpenCall {
    MfcRecordset *recordset;
    const WCHAR *sql;
} RecordsetOpenCall;

static void recordset_open_call(void *context) {
    RecordsetOpenCall *call = context;
    MfcRecordset *recordset = call->recordset;
    recordset->vtable->on_set_options(recordset, recordset->hstmt);
    const BOOL deferred = !recordset->fields && !recordset->params;
    if (!deferred)
        MfcRecordsetAllocStatusArrays(recordset);
    MfcRecordsetBuildSQL(recordset, call->sql);
    MfcRecordsetPrepareAndExecute(recordset);
    MfcRecordsetAllocAndCacheFieldInfo(recordset);
    MfcRecordsetAllocRowset(recordset);
    if (deferred && (recordset->fields || recordset->params))
        MfcRecordsetAllocStatusArrays(recordset);
    recordset->vtable->pre_bind_fields(recordset);
    recordset->vtable->move(recordset, 1, SQL_FETCH_NEXT);
    recordset->bof = recordset->eof;
}

BOOL MFC_THISCALL MfcRecordsetOpen(MfcRecordset *recordset, UINT type, const WCHAR *sql, DWORD options) {
    if (!recordset || MfcRecordsetIsOpen(recordset))
        AfxThrowInvalidArgException();
    if (type != (UINT)-1 && type > rs_dynamic)
        AfxThrowInvalidArgException();
    if ((options & (rs_read_only | rs_append_only)) == (rs_read_only | rs_append_only))
        AfxThrowInvalidArgException();
    if ((options & rs_optimize_bulk_add) && !(options & rs_append_only))
        AfxThrowInvalidArgException();
    if (type == rs_forward_only && (options & rs_skip_deleted))
        AfxThrowInvalidArgException();
    MfcRecordsetSetState(recordset, (int)type, sql, options);
    if (!MfcRecordsetAllocHstmt(recordset))
        return FALSE;
    RecordsetOpenCall call = {recordset, sql};
    const void *info = NULL;
    MfcException *exception = mfc_call_guarded(recordset_open_call, &call, &info);
    if (exception) {
        recordset->vtable->close(recordset);
        mfc_rethrow(exception, info);
    }
    return TRUE;
}

// 陳述式已配置但狀態不明（m_lOpen==-1）時以 SQLNumResultCols 探測：函式順序錯誤（S1010）代表尚未執行。
BOOL MFC_THISCALL MfcRecordsetIsOpen(const MfcRecordset *recordset) {
    if (!recordset->hstmt)
        return FALSE;
    if (recordset->open == 1)
        return TRUE;
    SQLSMALLINT columns = 0;
    const SQLRETURN rc = ODBC_RETRY(SQLNumResultCols(recordset->hstmt, &columns));
    if (!rs_check(recordset, rc)) {
        MfcRecordset *self = (MfcRecordset *)recordset;
        MfcDBException *exception = rs_diagnostics(self, rc, self->hstmt);
        if (rs_text_contains(&exception->state_native_origin, L"State:S1010")) {
            rs_delete_exception(exception);
            return FALSE;
        }
        db_exception_throw_object(exception);
    }
    return columns != 0;
}

void MFC_THISCALL MfcRecordsetClose(MfcRecordset *recordset) {
    if (!recordset || !recordset->database)
        AfxThrowInvalidArgException();
    string_empty(&recordset->cursor_name, string_wide);
    if (recordset->field_infos && recordset->fields && recordset->check_cache_for_dirty_fields)
        MfcRecordsetFreeDataCache(recordset);
    MfcRecordsetFreeRowset(recordset);
    recordset->edit_mode = rs_no_mode;
    MfcOperatorDelete(recordset->field_infos);
    recordset->field_infos = NULL;
    rs_delete_field_infos(recordset);
    MfcOperatorDelete(recordset->field_flags);
    recordset->field_flags = NULL;
    MfcOperatorDelete(recordset->param_flags);
    recordset->param_flags = NULL;
    if (recordset->field_proxy) {
        for (UINT index = 0; index < recordset->proxy_fields; ++index)
            MfcOperatorDelete(recordset->field_proxy[index]);
        MfcOperatorDelete(recordset->field_proxy);
        recordset->field_proxy = NULL;
    }
    if (recordset->param_proxy) {
        for (UINT index = 0; index < recordset->proxy_params; ++index)
            MfcOperatorDelete(recordset->param_proxy[index]);
        MfcOperatorDelete(recordset->param_proxy);
        recordset->param_proxy = NULL;
    }
    recordset->proxy_fields = recordset->proxy_params = 0;
    MfcOperatorDelete(recordset->param_length);
    recordset->param_length = NULL;
    if (recordset->hstmt) {
        SQLFreeStmt(recordset->hstmt, SQL_DROP);
        recordset->hstmt = SQL_NULL_HSTMT;
    }
    if (recordset->hstmt_update) {
        SQLFreeStmt(recordset->hstmt_update, SQL_DROP);
        recordset->hstmt_update = SQL_NULL_HSTMT;
    }
    rs_remove_from_database(recordset);
    recordset->open = 0;
    recordset->bof = recordset->eof = TRUE;
    recordset->deleted = recordset->appendable = recordset->updatable = recordset->scrollable = FALSE;
    recordset->rebind_params = recordset->long_binary_columns = recordset->lock_mode = FALSE;
    recordset->fields_bound = 0;
    recordset->result_columns = -1;
}

// ---- 捲動 ----

void MFC_THISCALL MfcRecordsetResetCursor(MfcRecordset *recordset) {
    recordset->current_record = -1;
    recordset->eof = recordset->bof = recordset->eof_seen = recordset->deleted = FALSE;
    recordset->record_count = 0;
}

void MFC_THISCALL MfcRecordsetCheckRowsetCurrencyStatus(MfcRecordset *recordset, int type_value, LONG rows) {
    const SQLUSMALLINT type = (SQLUSMALLINT)type_value;
    if (!recordset->scrollable && type != SQL_FETCH_NEXT)
        rs_throw(recordset, AFX_SQL_ERROR_FORWARD_ONLY, NULL);
    if (recordset->eof && recordset->bof)
        rs_throw(recordset, AFX_SQL_ERROR_NO_DATA_FOUND, NULL);
    if (recordset->open_type == rs_dynamic)
        return;
    if (recordset->eof && (type == SQL_FETCH_NEXT || (type == SQL_FETCH_RELATIVE && rows > 0)))
        rs_throw(recordset, AFX_SQL_ERROR_NO_DATA_FOUND, NULL);
    if (recordset->bof && (type == SQL_FETCH_PRIOR || (type == SQL_FETCH_RELATIVE && rows < 0)))
        rs_throw(recordset, AFX_SQL_ERROR_NO_DATA_FOUND, NULL);
}

// SQL_SUCCESS_WITH_INFO 的截斷（01004）與列擷取錯誤（01S01）轉成 MFC 錯誤碼；長二進位繫結的截斷不視為錯誤。
void MFC_THISCALL MfcRecordsetCheckRowsetError(MfcRecordset *recordset, int code) {
    const SQLRETURN rc = (SQLRETURN)code;
    if (rc == SQL_SUCCESS_WITH_INFO) {
        MfcDBException *exception = rs_diagnostics(recordset, rc, recordset->hstmt);
        const BOOL truncated = rs_text_contains(&exception->state_native_origin, L"State:01004");
        const BOOL row_fetch = !truncated && rs_text_contains(&exception->state_native_origin, L"State:01S01");
        rs_delete_exception(exception);
        if (truncated) {
            const MfcDatabase *database = rs_database(recordset);
            if (!((database->update_options & AFX_SQL_SETPOSUPDATES) && recordset->long_binary_columns))
                rs_throw(recordset, AFX_SQL_ERROR_DATA_TRUNCATED, NULL);
        } else if (row_fetch) {
            rs_throw(recordset, AFX_SQL_ERROR_ROW_FETCH, NULL);
        }
    } else if (!rs_check(recordset, rc)) {
        rs_throw(recordset, rc, NULL);
    }
}

int MFC_THISCALL MfcRecordsetFetchData(MfcRecordset *recordset, int type_value, LONG rows, DWORD *fetched) {
    const SQLUSMALLINT type = (SQLUSMALLINT)type_value;
    SQLRETURN rc;
    if (recordset->open_type == rs_forward_only && !(recordset->options & rs_extended_fetch)) {
        rc = ODBC_RETRY(SQLFetch(recordset->hstmt));
        if (!fetched)
            AfxThrowInvalidArgException();
        *fetched = 1;
        recordset->deleted = FALSE;
    } else {
        rc = ODBC_RETRY(SQLExtendedFetch(recordset->hstmt, type, rows, (SQLULEN *)fetched, recordset->row_status));
        if (rc == SQL_SUCCESS || rc == SQL_SUCCESS_WITH_INFO)
            recordset->deleted = recordset->row_status && recordset->row_status[0] == SQL_ROW_DELETED;
    }
    recordset->vtable->check_rowset_error(recordset, rc);
    return rc;
}

// skipDeletedRecords：沿移動方向逐列擷取，直到落在未刪除的列（相對移動則數滿 |n| 個未刪除列）。
void MFC_THISCALL MfcRecordsetSkipDeletedRecords(MfcRecordset *recordset, int type_value, LONG rows, DWORD *fetched,
                                                SQLSMALLINT *result) {
    const SQLUSMALLINT type = (SQLUSMALLINT)type_value;
    if (!result)
        AfxThrowInvalidArgException();
    if (type == SQL_FETCH_RELATIVE && rows == 0) {
        *result = (SQLSMALLINT)MfcRecordsetFetchData(recordset, SQL_FETCH_RELATIVE, 0, fetched);
        return;
    }
    LONG remaining = rows < 0 ? -rows : rows;
    SQLUSMALLINT next = type;
    if (type == SQL_FETCH_FIRST)
        next = SQL_FETCH_NEXT;
    else if (type == SQL_FETCH_LAST)
        next = SQL_FETCH_PRIOR;
    else if (type == SQL_FETCH_RELATIVE)
        next = rows > 0 ? SQL_FETCH_NEXT : SQL_FETCH_PRIOR;
    BOOL done;
    *result = (SQLSMALLINT)MfcRecordsetFetchData(recordset, type == SQL_FETCH_RELATIVE ? next : type, 1, fetched);
    if (type == SQL_FETCH_RELATIVE)
        done = !recordset->deleted && --remaining == 0;
    else
        done = !recordset->deleted;
    while (*result != SQL_NO_DATA && !done) {
        *result = (SQLSMALLINT)MfcRecordsetFetchData(recordset, next, 1, fetched);
        if (type == SQL_FETCH_RELATIVE)
            done = !recordset->deleted && --remaining == 0;
        else
            done = !recordset->deleted;
    }
}

static void rs_set_record_count(MfcRecordset *recordset, SQLRETURN rc) {
    if (rc != SQL_NO_DATA && !recordset->eof_seen && recordset->current_record != -2 &&
        recordset->record_count < recordset->current_record + 1)
        recordset->record_count = recordset->current_record + 1;
}

// 依擷取方向與結果維護目前列號、已知筆數與 BOF／EOF。
void MFC_THISCALL MfcRecordsetSetRowsetCurrencyStatus(MfcRecordset *recordset, int code, int type_value, LONG rows,
                                                     DWORD fetched) {
    (void)fetched;
    const SQLRETURN rc = (SQLRETURN)code;
    const SQLUSMALLINT type = (SQLUSMALLINT)type_value;
    LONG direction = 0;
    switch (type) {
    case SQL_FETCH_NEXT:
        direction = 1;
        if (recordset->current_record != -2 && rc != SQL_NO_DATA)
            recordset->current_record += rows;
        rs_set_record_count(recordset, rc);
        if (!recordset->eof_seen && rc == SQL_NO_DATA && recordset->record_count == recordset->current_record + 1)
            recordset->eof_seen = TRUE;
        break;
    case SQL_FETCH_FIRST:
        direction = 1;
        if (rc == SQL_NO_DATA) {
            recordset->record_count = 0;
            recordset->current_record = -2;
        } else {
            recordset->current_record = 0;
        }
        break;
    case SQL_FETCH_LAST:
        direction = -1;
        if (rc == SQL_NO_DATA) {
            recordset->record_count = 0;
            recordset->current_record = -2;
        } else {
            recordset->current_record = recordset->eof_seen ? recordset->record_count - 1 : -2;
        }
        break;
    case SQL_FETCH_PRIOR:
        direction = -1;
        if (!recordset->eof && recordset->current_record != -2 && rc != SQL_NO_DATA)
            recordset->current_record += rows;
        break;
    case SQL_FETCH_ABSOLUTE:
        direction = rows;
        if (rc == SQL_NO_DATA) {
            recordset->current_record = -2;
            break;
        }
        recordset->current_record =
            rows > 0 ? rows - 1 : (recordset->eof_seen ? recordset->record_count + rows : -2);
        rs_set_record_count(recordset, rc);
        break;
    case SQL_FETCH_RELATIVE:
        direction = rows;
        if (recordset->current_record != -2 && rc != SQL_NO_DATA)
            recordset->current_record += rows;
        if (rc != SQL_NO_DATA)
            rs_set_record_count(recordset, rc);
        break;
    case SQL_FETCH_BOOKMARK:
        recordset->current_record = -2;
        break;
    default:
        break;
    }
    if (rc != SQL_NO_DATA) {
        recordset->bof = recordset->eof = FALSE;
    } else if (type == SQL_FETCH_FIRST || type == SQL_FETCH_LAST || type == SQL_FETCH_BOOKMARK) {
        recordset->bof = recordset->eof = TRUE;
    } else {
        recordset->eof = direction >= 0;
        recordset->bof = !recordset->eof;
    }
}

void MFC_THISCALL MfcRecordsetMove(MfcRecordset *recordset, LONG rows, int type_value) {
    const SQLUSMALLINT type = (SQLUSMALLINT)type_value;
    if (recordset->fields_bound == 0) {
        MfcRecordsetInitRecord(recordset);
        MfcRecordsetResetCursor(recordset);
    }
    if (recordset->fields_bound > 0) {
        if (recordset->field_flags)
            memset(recordset->field_flags, 0, recordset->fields);
        recordset->edit_mode = rs_no_mode;
    }
    MfcRecordsetCheckRowsetCurrencyStatus(recordset, type, rows);
    SQLSMALLINT rc = SQL_SUCCESS;
    const BOOL skippable = type == SQL_FETCH_NEXT || type == SQL_FETCH_FIRST || type == SQL_FETCH_LAST ||
                           type == SQL_FETCH_PRIOR || type == SQL_FETCH_RELATIVE;
    if (skippable && (recordset->options & rs_skip_deleted))
        MfcRecordsetSkipDeletedRecords(recordset, type, rows, &recordset->rows_fetched, &rc);
    else
        rc = (SQLSMALLINT)MfcRecordsetFetchData(recordset, type, rows, &recordset->rows_fetched);
    recordset->vtable->set_rowset_currency_status(recordset, rc, type, rows, recordset->rows_fetched);
    if (recordset->fields > 0 && !recordset->eof && !recordset->bof && !rs_is_multi_row(recordset))
        MfcRecordsetFixups(recordset);
}

void MFC_THISCALL MfcRecordsetRefreshRowset(MfcRecordset *recordset, int row, int lock) {
    ODBC_RETRY(SQLSetPos(recordset->hstmt, (SQLSETPOSIROW)(SQLUSMALLINT)row, SQL_REFRESH, (SQLUSMALLINT)lock));
    if (recordset->fields > 0 && !recordset->eof && !recordset->bof && !rs_is_multi_row(recordset))
        MfcRecordsetFixups(recordset);
}

void MFC_THISCALL MfcRecordsetSetRowsetCursorPosition(MfcRecordset *recordset, int row, int lock) {
    ODBC_RETRY(SQLSetPos(recordset->hstmt, (SQLSETPOSIROW)(SQLUSMALLINT)row, SQL_POSITION, (SQLUSMALLINT)lock));
}

BOOL MFC_THISCALL MfcRecordsetFlushResultSet(MfcRecordset *recordset) {
    const SQLRETURN rc = ODBC_RETRY(SQLMoreResults(recordset->hstmt));
    if (!rs_check(recordset, rc))
        AfxThrowDBException(rc, recordset->database, recordset->hstmt);
    MfcRecordsetResetCursor(recordset);
    if (recordset->fields_bound > 0)
        MfcRecordsetFixups(recordset);
    return rc != SQL_NO_DATA;
}

typedef struct RecordsetRequeryCall {
    MfcRecordset *recordset;
    MfcString saved_sql;
    BOOL result;
} RecordsetRequeryCall;

static void recordset_requery_call(void *context) {
    RecordsetRequeryCall *call = context;
    MfcRecordset *recordset = call->recordset;
    if (!rs_text_equal(recordset->filter.characters, recordset->requery_filter.characters) ||
        !rs_text_equal(recordset->sort.characters, recordset->requery_sort.characters)) {
        // 篩選或排序改變：以新的條件重新開啟（Open 會改寫 m_strRequerySQL，先複製一份）。
        string_assign(&recordset->requery_filter, &recordset->filter, string_wide);
        string_assign(&recordset->requery_sort, &recordset->sort, string_wide);
        string_assign(&call->saved_sql, &recordset->requery_sql, string_wide);
        recordset->vtable->close(recordset);
        const WCHAR *sql = db_string_length(&call->saved_sql) ? call->saved_sql.characters : NULL;
        call->result = recordset->vtable->open(recordset, recordset->open_type, sql, recordset->options);
        return;
    }
    SQLFreeStmt(recordset->hstmt, SQL_CLOSE);
    recordset->open = 0;
    MfcRecordsetRebindParams(recordset, recordset->hstmt);
    const SQLRETURN rc = ODBC_RETRY(SQLExecute(recordset->hstmt));
    if (!rs_check(recordset, rc))
        rs_throw(recordset, rc, NULL);
    recordset->open = 1;
    MfcRecordsetResetCursor(recordset);
    recordset->vtable->move(recordset, 1, SQL_FETCH_NEXT);
    recordset->bof = recordset->eof;
    call->result = TRUE;
}

BOOL MFC_THISCALL MfcRecordsetRequery(MfcRecordset *recordset) {
    if (recordset->options & rs_execute_direct)
        return FALSE;
    RecordsetRequeryCall call = {.recordset = recordset};
    MfcStringInit(&call.saved_sql);
    const void *info = NULL;
    MfcException *exception = mfc_call_guarded(recordset_requery_call, &call, &info);
    MfcStringDestroy(&call.saved_sql);
    if (exception) {
        recordset->vtable->close(recordset);
        mfc_rethrow(exception, info);
    }
    return call.result;
}

void MFC_THISCALL MfcRecordsetCancel(MfcRecordset *recordset) {
    SQLCancel(recordset->hstmt);
    if (recordset->hstmt_update)
        SQLCancel(recordset->hstmt_update);
}

// ---- 書籤 ----

BOOL MFC_THISCALL MfcRecordsetCanBookmark(const MfcRecordset *recordset) {
    const MfcDatabase *database = recordset->database;
    if (!database || !database->hdbc)
        AfxThrowInvalidArgException();
    if ((recordset->options & rs_use_bookmarks) &&
        (recordset->open_type != rs_forward_only || (recordset->options & rs_extended_fetch)))
        return (database->bookmark_attributes & SQL_BP_SCROLL) != 0;
    return FALSE;
}

static void rs_check_bookmarks(MfcRecordset *recordset) {
    if (!(recordset->options & rs_use_bookmarks))
        rs_throw(recordset, AFX_SQL_ERROR_BOOKMARKS_NOT_ENABLED, NULL);
    if (!MfcRecordsetCanBookmark(recordset))
        rs_throw(recordset, AFX_SQL_ERROR_BOOKMARKS_NOT_SUPPORTED, NULL);
}

void MFC_THISCALL MfcRecordsetGetBookmark(MfcRecordset *recordset, MfcDBVariant *bookmark) {
    rs_check_bookmarks(recordset);
    if (bookmark->type != dbvt_long) {
        MfcDBVariantClear(bookmark);
        bookmark->type = dbvt_long;
        bookmark->value.long_value = 0;
    }
    SQLLEN length = 0;
    const SQLRETURN rc = ODBC_RETRY(SQLGetData(recordset->hstmt, 0, SQL_C_ULONG, &bookmark->value.long_value,
                                               sizeof(bookmark->value.long_value), &length));
    if (!rs_check(recordset, rc))
        rs_throw(recordset, rc, NULL);
}

void MFC_THISCALL MfcRecordsetSetBookmark(MfcRecordset *recordset, const MfcDBVariant *bookmark) {
    rs_check_bookmarks(recordset);
    recordset->vtable->move(recordset, bookmark->value.long_value, SQL_FETCH_BOOKMARK);
}

// ---- 動態取值（GetFieldValue 家族與其靜態輔助） ----

// SQL 型別 → 預設 C 型別（BIGINT、NUMERIC、DECIMAL 以寬字串取回，避免精度遺失）。
int WINAPI MfcRecordsetGetDefaultFieldType(int sql_type_value) {
    switch ((SQLSMALLINT)sql_type_value) {
    case SQL_WLONGVARCHAR: case SQL_WVARCHAR: case SQL_WCHAR: case SQL_BIGINT: case SQL_NUMERIC: case SQL_DECIMAL:
        return SQL_C_WCHAR;
    case SQL_BIT:
        return SQL_C_BIT;
    case SQL_TINYINT:
        return SQL_C_UTINYINT;
    case SQL_LONGVARBINARY: case SQL_VARBINARY: case SQL_BINARY:
        return SQL_C_BINARY;
    case SQL_LONGVARCHAR: case SQL_CHAR: case SQL_VARCHAR:
        return SQL_C_CHAR;
    case SQL_INTEGER:
        return SQL_C_SLONG;
    case SQL_SMALLINT:
        return SQL_C_SSHORT;
    case SQL_FLOAT: case SQL_DOUBLE:
        return SQL_C_DOUBLE;
    case SQL_REAL:
        return SQL_C_FLOAT;
    case SQL_DATE: case SQL_TIME: case SQL_TIMESTAMP:
        return SQL_C_TIMESTAMP;
    default:
        return 0;
    }
}

// 文字緩衝的初始字元數（含結尾 NUL）：長資料型別先取最小量，再由 GetLong*DataAndCleanup 依實際長度補讀。
LONG WINAPI MfcRecordsetGetTextLen(int sql_type_value, DWORD precision) {
    const SQLSMALLINT type = (SQLSMALLINT)sql_type_value;
    if (type == SQL_LONGVARCHAR || type == SQL_LONGVARBINARY)
        return 1;
    if (type == SQL_WLONGVARCHAR)
        return 2;
    const LONG length = (LONG)precision + 1;
    if (type < SQL_NUMERIC)
        return length;
    if (type <= SQL_DECIMAL)
        return length + 2;
    if (type <= SQL_SMALLINT)
        return length + 1;
    if (type <= SQL_DOUBLE)
        return length + 2;
    return length;
}

// 依 C 型別設定 CDBVariant 並回傳 SQLGetData 的目標緩衝；*length 為緩衝大小（文字型別為字元數）。
void *WINAPI MfcRecordsetGetDataBuffer(MfcDBVariant *variant, int c_type_value, LONG *length, int sql_type_value,
                                       DWORD precision) {
    if (!length)
        AfxThrowInvalidArgException();
    const SQLSMALLINT c_type = (SQLSMALLINT)c_type_value, sql_type = (SQLSMALLINT)sql_type_value;
    switch (c_type) {
    case SQL_C_BIT:
        variant->type = dbvt_bool;
        variant->value.boolean = 0;
        *length = sizeof(BOOL);
        return &variant->value;
    case SQL_C_UTINYINT:
        variant->type = dbvt_uchar;
        *length = sizeof(unsigned char);
        return &variant->value;
    case SQL_C_SSHORT:
        variant->type = dbvt_short;
        *length = sizeof(short);
        return &variant->value;
    case SQL_C_SLONG:
        variant->type = dbvt_long;
        *length = sizeof(LONG);
        return &variant->value;
    case SQL_C_FLOAT:
        variant->type = dbvt_single;
        *length = sizeof(float);
        return &variant->value;
    case SQL_C_DOUBLE:
        variant->type = dbvt_double;
        *length = sizeof(double);
        return &variant->value;
    case SQL_C_TIMESTAMP:
        variant->value.date = mfc_allocate(sizeof(TIMESTAMP_STRUCT));
        variant->type = dbvt_date;
        *length = sizeof(TIMESTAMP_STRUCT);
        return variant->value.date;
    case SQL_C_WCHAR:
    case SQL_C_CHAR: {
        MfcString *text = MfcStringInit(mfc_allocate(sizeof(MfcString)));
        variant->value.string = text;
        variant->type = c_type == SQL_C_WCHAR ? dbvt_wstring : dbvt_astring;
        const unsigned width = c_type == SQL_C_WCHAR ? string_wide : string_ansi;
        *length = MfcRecordsetGetTextLen(sql_type, precision);
        void *buffer = string_prepare(text, *length, width);
        string_set_length(text, *length, width);
        return buffer;
    }
    case SQL_C_BINARY: {
        MfcLongBinary *binary = MfcLongBinaryConstruct(mfc_allocate(sizeof(MfcLongBinary)));
        variant->value.binary = binary;
        variant->type = dbvt_binary;
        *length = sql_type == SQL_LONGVARBINARY || !precision ? 1 : (LONG)precision;
        binary->data = GlobalAlloc(GMEM_MOVEABLE, (SIZE_T)*length);
        if (!binary->data)
            AfxThrowMemoryException();
        binary->length = (SIZE_T)*length;
        return GlobalLock(binary->data);
    }
    default:
        return NULL;
    }
}

LONG WINAPI MfcRecordsetGetData(MfcDatabase *database, SQLHSTMT statement, int column, int c_type, void *buffer,
                                LONG length, int sql_type) {
    (void)sql_type;
    SQLLEN actual = 0;
    const SQLRETURN rc = ODBC_RETRY(SQLGetData(statement, (SQLUSMALLINT)column, (SQLSMALLINT)c_type, buffer, length,
                                               &actual));
    if (rc != SQL_SUCCESS && rc != SQL_SUCCESS_WITH_INFO)
        AfxThrowDBException(rc, database, statement);
    return (LONG)actual;
}

static BOOL rs_long_text_type(SQLSMALLINT type) {
    return type == SQL_WLONGVARCHAR || type == SQL_LONGVARCHAR || type == SQL_LONGVARBINARY || type == SQL_VARCHAR ||
           type == SQL_WVARCHAR;
}

// 第一次 SQLGetData 只讀到緩衝大小；變長／長文字欄位依回報的總長放大字串後續讀其餘部分。
// 驅動回報 SQL_NO_TOTAL 時逐段放大直到讀完。width 為字元寬度，actual 與 length 以字元計。
static void rs_long_char_data(MfcDatabase *database, SQLHSTMT statement, SQLSMALLINT column, LONG actual,
                              void **buffer, LONG length, MfcString *text, SQLSMALLINT sql_type, SQLSMALLINT c_type,
                              unsigned width) {
    if (actual >= 0 && actual < length) {
        string_release_buffer(text, actual, width);
        return;
    }
    if (actual >= 0 && !rs_long_text_type(sql_type)) {
        string_release_buffer(text, length > 0 ? length - 1 : 0, width);
        return;
    }
    if (actual > 0x7ffffffe)
        AfxThrowMemoryException();
    if (!buffer)
        AfxThrowInvalidArgException();
    LONG kept = length > 0 ? length - 1 : 0;
    LONG total = actual >= 0 ? actual : kept * 2 + 256;
    for (;;) {
        if (total < kept)
            total = kept;
        BYTE *characters = string_prepare(text, total + 1, width);
        string_set_length(text, total, width);
        *buffer = characters + (size_t)kept * width;
        SQLLEN rest = 0;
        const LONG room = total - kept + 1;
        const SQLRETURN rc =
            ODBC_RETRY(SQLGetData(statement, (SQLUSMALLINT)column, c_type, *buffer, (SQLLEN)room * width, &rest));
        if (rc == SQL_NO_DATA) {
            string_release_buffer(text, kept, width);
            return;
        }
        if (rc != SQL_SUCCESS && rc != SQL_SUCCESS_WITH_INFO)
            AfxThrowDBException(rc, database, statement);
        // rest 是這次呼叫前尚未讀取的總長（位元組）；全部放得下就結束。
        if (rest >= 0 && rest / (SQLLEN)width < room) {
            string_release_buffer(text, kept + (LONG)(rest / (SQLLEN)width), width);
            return;
        }
        if (rc == SQL_SUCCESS) {
            string_release_buffer(text, -1, width);
            return;
        }
        const LONG start = kept;
        kept = start + room - 1;
        total = rest >= 0 ? start + (LONG)(rest / (SQLLEN)width) : total * 2;
    }
}

void WINAPI MfcRecordsetGetLongCharDataAndCleanupW(MfcDatabase *database, SQLHSTMT statement, int column, LONG actual,
                                                   void **buffer, LONG length, MfcString *text, int sql_type,
                                                   int c_type) {
    rs_long_char_data(database, statement, (SQLSMALLINT)column, actual, buffer, length, text, (SQLSMALLINT)sql_type,
                      (SQLSMALLINT)c_type, string_wide);
}

void WINAPI MfcRecordsetGetLongCharDataAndCleanupA(MfcDatabase *database, SQLHSTMT statement, int column, LONG actual,
                                                   void **buffer, LONG length, MfcString *text, int sql_type,
                                                   int c_type) {
    rs_long_char_data(database, statement, (SQLSMALLINT)column, actual, buffer, length, text, (SQLSMALLINT)sql_type,
                      (SQLSMALLINT)c_type, string_ansi);
}

// 長二進位：解鎖第一次的緩衝；總長超過時重新配置 HGLOBAL 並讀取剩餘部分，最後記錄實際長度。
void WINAPI MfcRecordsetGetLongBinaryDataAndCleanup(MfcDatabase *database, SQLHSTMT statement, int column, LONG actual,
                                                    void **buffer, LONG length, MfcDBVariant *variant, int sql_type) {
    MfcLongBinary *binary = variant->value.binary;
    GlobalUnlock(binary->data);
    if (actual >= 0 && actual <= length) {
        binary->length = (SIZE_T)actual;
        return;
    }
    if ((SQLSMALLINT)sql_type != SQL_LONGVARBINARY || actual < 0) {
        binary->length = (SIZE_T)length;
        return;
    }
    HGLOBAL grown = GlobalReAlloc(binary->data, (SIZE_T)actual, GMEM_MOVEABLE);
    if (!grown)
        AfxThrowMemoryException();
    binary->data = grown;
    binary->length = (SIZE_T)actual;
    if (!buffer)
        AfxThrowInvalidArgException();
    *buffer = (BYTE *)GlobalLock(grown) + length;
    SQLLEN rest = 0;
    const SQLRETURN rc = ODBC_RETRY(SQLGetData(statement, (SQLUSMALLINT)column, SQL_C_BINARY, *buffer,
                                               actual - length, &rest));
    if (rc != SQL_SUCCESS && rc != SQL_SUCCESS_WITH_INFO)
        AfxThrowDBException(rc, database, statement);
    GlobalUnlock(grown);
}

SQLSMALLINT MFC_THISCALL MfcRecordsetGetFieldIndexByName(MfcRecordset *recordset, const WCHAR *name) {
    if (!name)
        AfxThrowOleException(E_FAIL);
    for (int column = 0; column < recordset->result_columns; ++column) {
        const WCHAR *candidate = recordset->odbc_field_infos[column].name.characters;
        int index = 0;
        while (candidate[index] && candidate[index] == name[index])
            ++index;
        if (candidate[index] == name[index])
            return (SQLSMALLINT)column;
    }
    rs_throw(recordset, AFX_SQL_ERROR_FIELD_NOT_FOUND, NULL);
}

static const MfcODBCFieldInfo *rs_column(MfcRecordset *recordset, SQLSMALLINT index) {
    if (index < 0 || index >= recordset->result_columns)
        rs_throw(recordset, AFX_SQL_ERROR_FIELD_NOT_FOUND, NULL);
    return &recordset->odbc_field_infos[index];
}

static void rs_field_text(MfcRecordset *recordset, SQLSMALLINT index, MfcString *text, unsigned width) {
    if (recordset->result_columns <= 0)
        return;
    const MfcODBCFieldInfo *info = rs_column(recordset, index);
    const SQLSMALLINT c_type = width == string_wide ? SQL_C_WCHAR : SQL_C_CHAR;
    const LONG length = MfcRecordsetGetTextLen(info->sql_type, info->precision);
    void *buffer = string_prepare(text, length, width);
    string_set_length(text, length, width);
    const LONG actual = MfcRecordsetGetData(recordset->database, recordset->hstmt, index + 1, c_type, buffer,
                                            length * (LONG)width, info->sql_type);
    if (actual == SQL_NULL_DATA) {
        string_set_length(text, 0, width);
        string_empty(text, width);
        return;
    }
    rs_long_char_data(recordset->database, recordset->hstmt, index + 1, actual >= 0 ? actual / (LONG)width : actual,
                      &buffer, length, text, info->sql_type, c_type, width);
}

void MFC_THISCALL MfcRecordsetGetFieldValueTextW(MfcRecordset *recordset, int index, MfcString *text) {
    rs_field_text(recordset, (SQLSMALLINT)index, text, string_wide);
}

void MFC_THISCALL MfcRecordsetGetFieldValueTextA(MfcRecordset *recordset, int index, MfcString *text) {
    rs_field_text(recordset, (SQLSMALLINT)index, text, string_ansi);
}

void MFC_THISCALL MfcRecordsetGetFieldValueNameW(MfcRecordset *recordset, const WCHAR *name, MfcString *text) {
    if (!recordset || !MfcRecordsetIsOpen(recordset) || !name)
        AfxThrowInvalidArgException();
    if (recordset->result_columns > 0)
        rs_field_text(recordset, MfcRecordsetGetFieldIndexByName(recordset, name), text, string_wide);
}

void MFC_THISCALL MfcRecordsetGetFieldValueNameA(MfcRecordset *recordset, const WCHAR *name, MfcString *text) {
    if (!recordset || !MfcRecordsetIsOpen(recordset) || !name)
        AfxThrowInvalidArgException();
    if (recordset->result_columns > 0)
        rs_field_text(recordset, MfcRecordsetGetFieldIndexByName(recordset, name), text, string_ansi);
}

void MFC_THISCALL MfcRecordsetGetFieldValueVariant(MfcRecordset *recordset, int index_value, MfcDBVariant *variant,
                                                  int type_value) {
    MfcDBVariantClear(variant);
    if (recordset->result_columns <= 0)
        return;
    const SQLSMALLINT index = (SQLSMALLINT)index_value;
    const MfcODBCFieldInfo *info = rs_column(recordset, index);
    SQLSMALLINT c_type = (SQLSMALLINT)type_value;
    if (c_type == RS_DEFAULT_FIELD_TYPE)
        c_type = (SQLSMALLINT)MfcRecordsetGetDefaultFieldType(info->sql_type);
    LONG length = 0;
    void *buffer = MfcRecordsetGetDataBuffer(variant, c_type, &length, info->sql_type, info->precision);
    const LONG bytes = variant->type == dbvt_wstring ? length * (LONG)sizeof(WCHAR) : length;
    const LONG actual = MfcRecordsetGetData(recordset->database, recordset->hstmt, index + 1, c_type, buffer, bytes,
                                            info->sql_type);
    if (actual == SQL_NULL_DATA) {
        if (variant->type == dbvt_binary)
            GlobalUnlock(variant->value.binary->data);
        MfcDBVariantClear(variant);
        return;
    }
    switch (c_type) {
    case SQL_C_WCHAR:
        rs_long_char_data(recordset->database, recordset->hstmt, index + 1,
                          actual >= 0 ? actual / (LONG)sizeof(WCHAR) : actual, &buffer, length, variant->value.string,
                          info->sql_type, c_type, string_wide);
        break;
    case SQL_C_CHAR:
        rs_long_char_data(recordset->database, recordset->hstmt, index + 1, actual, &buffer, length,
                          variant->value.string, info->sql_type, c_type, string_ansi);
        break;
    case SQL_C_BINARY:
        MfcRecordsetGetLongBinaryDataAndCleanup(recordset->database, recordset->hstmt, index + 1, actual, &buffer,
                                                length, variant, info->sql_type);
        break;
    default:
        break;
    }
}

void MFC_THISCALL MfcRecordsetGetFieldValueNameVariant(MfcRecordset *recordset, const WCHAR *name,
                                                      MfcDBVariant *variant, int type) {
    if (recordset->result_columns <= 0) {
        MfcDBVariantClear(variant);
        return;
    }
    MfcRecordsetGetFieldValueVariant(recordset, MfcRecordsetGetFieldIndexByName(recordset, name), variant, type);
}

void MFC_THISCALL MfcRecordsetGetODBCFieldInfoIndex(MfcRecordset *recordset, int index_value, MfcODBCFieldInfo *info) {
    if (recordset->result_columns <= 0)
        return;
    const SQLSMALLINT index = (SQLSMALLINT)index_value;
    if (!info || index < 0 || index >= recordset->result_columns)
        AfxThrowInvalidArgException();
    const MfcODBCFieldInfo *source = &recordset->odbc_field_infos[index];
    string_assign(&info->name, &source->name, string_wide);
    info->sql_type = source->sql_type;
    info->precision = source->precision;
    info->scale = source->scale;
    info->nullability = source->nullability;
}

void MFC_THISCALL MfcRecordsetGetODBCFieldInfoName(MfcRecordset *recordset, const WCHAR *name, MfcODBCFieldInfo *info) {
    if (recordset->result_columns > 0)
        MfcRecordsetGetODBCFieldInfoIndex(recordset, MfcRecordsetGetFieldIndexByName(recordset, name), info);
}

// ---- 新增、編輯、刪除 ----

void MFC_THISCALL MfcRecordsetAddNew(MfcRecordset *recordset) {
    if (!recordset->appendable)
        rs_throw(recordset, AFX_SQL_ERROR_RECORDSET_READONLY, NULL);
    if (rs_is_multi_row(recordset))
        return;
    if (recordset->check_cache_for_dirty_fields && recordset->fields) {
        if (recordset->edit_mode != rs_no_mode)
            MfcRecordsetLoadFields(recordset);
        MfcRecordsetStoreFields(recordset);
    }
    MfcRecordsetSetFieldNull(recordset, NULL, TRUE);
    MfcRecordsetSetFieldDirty(recordset, NULL, FALSE);
    recordset->edit_mode = rs_add_new;
}

void MFC_THISCALL MfcRecordsetEdit(MfcRecordset *recordset) {
    if (!recordset->updatable)
        rs_throw(recordset, AFX_SQL_ERROR_RECORDSET_READONLY, NULL);
    if (rs_is_multi_row(recordset))
        return;
    if (recordset->eof || recordset->bof || recordset->deleted)
        rs_throw(recordset, AFX_SQL_ERROR_NO_CURRENT_RECORD, NULL);
    if ((recordset->open_type == rs_dynaset || recordset->open_type == rs_dynamic) &&
        recordset->lock_mode == rs_pessimistic) {
        // 悲觀鎖定：定位到目前列（鎖定參數沿用 MFC 14 傳給驅動的值）。
        const SQLRETURN rc = ODBC_RETRY(SQLSetPos(recordset->hstmt, 1, SQL_POSITION, SQL_LOCK_UNLOCK));
        if (!rs_check(recordset, rc))
            rs_throw(recordset, rc, NULL);
    }
    if (recordset->check_cache_for_dirty_fields && recordset->fields) {
        if (recordset->edit_mode != rs_no_mode)
            MfcRecordsetLoadFields(recordset);
        MfcRecordsetStoreFields(recordset);
    }
    recordset->edit_mode = rs_edit;
}

void MFC_THISCALL MfcRecordsetCancelUpdate(MfcRecordset *recordset) {
    if (recordset->edit_mode == rs_no_mode)
        return;
    recordset->edit_mode = rs_no_mode;
    if (recordset->check_cache_for_dirty_fields && recordset->fields)
        MfcRecordsetLoadFields(recordset);
}

// SQLParamData／SQLPutData：把 CLongBinary 參數的資料送給驅動。
void MFC_THISCALL MfcRecordsetSendLongBinaryData(MfcRecordset *recordset, SQLHSTMT statement) {
    SQLPOINTER value = NULL;
    SQLRETURN rc = ODBC_RETRY(SQLParamData(statement, &value));
    while (rs_check(recordset, rc) && rc == SQL_NEED_DATA) {
        MfcLongBinary *binary = value;
        void *data = GlobalLock(binary->data);
        rc = ODBC_RETRY(SQLPutData(statement, data, (SQLLEN)binary->length));
        GlobalUnlock(binary->data);
        if (!rs_check(recordset, rc))
            break;
        rc = ODBC_RETRY(SQLParamData(statement, &value));
    }
    if (!rs_check(recordset, rc)) {
        MfcDBException *exception = rs_diagnostics(recordset, rc, statement);
        MfcRecordsetCancel(recordset);
        db_exception_throw_object(exception);
    }
}

void MFC_THISCALL MfcRecordsetExecuteSetPosUpdate(MfcRecordset *recordset) {
    SQLUSMALLINT operation, expected;
    if (recordset->edit_mode == rs_no_mode) {
        operation = SQL_DELETE;
        expected = SQL_ROW_DELETED;
    } else if (recordset->edit_mode == rs_edit) {
        operation = SQL_UPDATE;
        expected = SQL_ROW_UPDATED;
    } else {
        operation = SQL_ADD;
        expected = SQL_ROW_ADDED;
    }
    MfcRecordsetBindFieldsForUpdate(recordset);
    const SQLRETURN rc = ODBC_RETRY(SQLSetPos(recordset->hstmt, 1, operation, SQL_LOCK_NO_CHANGE));
    if (!rs_check(recordset, rc))
        AfxThrowDBException(rc, recordset->database, recordset->hstmt);
    if (rc == SQL_NEED_DATA)
        MfcRecordsetSendLongBinaryData(recordset, recordset->hstmt);
    else if (rc == SQL_SUCCESS_WITH_INFO && recordset->row_status && recordset->row_status[0] != expected)
        rs_throw(recordset, AFX_SQL_ERROR_UPDATE_DELETE_FAILED, NULL);
    MfcRecordsetUnbindFieldsForUpdate(recordset);
}

void MFC_THISCALL MfcRecordsetPrepareUpdateHstmt(MfcRecordset *recordset) {
    MfcDatabase *database = rs_database(recordset);
    if (recordset->hstmt_update) {
        SQLRETURN rc = SQLFreeStmt(recordset->hstmt_update, SQL_CLOSE);
        if (rs_check(recordset, rc)) {
            if (recordset->options & rs_optimize_bulk_add)
                return;
            rc = SQLFreeStmt(recordset->hstmt_update, SQL_RESET_PARAMS);
            if (rs_check(recordset, rc))
                return;
        }
        SQLFreeStmt(recordset->hstmt_update, SQL_DROP);
        recordset->hstmt_update = SQL_NULL_HSTMT;
    }
    const SQLRETURN rc = SQLAllocStmt(database->hdbc, &recordset->hstmt_update);
    if (!rs_check(recordset, rc))
        AfxThrowDBException(rc, database, recordset->hstmt_update);
    recordset->vtable->on_set_update_options(recordset, recordset->hstmt_update);
}

// 以 SQL 文字更新：INSERT INTO … VALUES、UPDATE … SET … WHERE CURRENT OF、DELETE FROM … WHERE CURRENT OF。
void MFC_THISCALL MfcRecordsetBuildUpdateSQL(MfcRecordset *recordset) {
    MfcString *text = &recordset->update_sql;
    switch (recordset->edit_mode) {
    case rs_add_new:
        rs_set_text(text, L"INSERT INTO ");
        db_append(text, recordset->table_name.characters);
        db_append(text, L" (");
        MfcRecordsetAppendNames(recordset, text, L",");
        string_set_at(text, db_string_length(text) - 1, ')', string_wide);
        db_append(text, L" VALUES (");
        MfcRecordsetAppendValues(recordset, recordset->hstmt_update, text, L",");
        string_set_at(text, db_string_length(text) - 1, ')', string_wide);
        break;
    case rs_edit:
        rs_set_text(text, L"UPDATE ");
        db_append(text, recordset->table_name.characters);
        db_append(text, L" SET ");
        MfcRecordsetAppendNamesValues(recordset, recordset->hstmt_update, text, L",");
        string_set_at(text, db_string_length(text) - 1, ' ', string_wide);
        break;
    default:
        rs_set_text(text, L"DELETE FROM ");
        db_append(text, recordset->table_name.characters);
        break;
    }
    if (recordset->edit_mode != rs_add_new) {
        if (!db_string_length(&recordset->cursor_name)) {
            SQLSMALLINT length = 0;
            WCHAR *buffer = string_prepare(&recordset->cursor_name, 41, string_wide);
            SQLRETURN rc = ODBC_RETRY(SQLGetCursorNameW(recordset->hstmt, (SQLWCHAR *)buffer, 41, &length));
            if (rs_check(recordset, rc) && length > 40) {
                buffer = string_prepare(&recordset->cursor_name, length + 1, string_wide);
                rc = ODBC_RETRY(SQLGetCursorNameW(recordset->hstmt, (SQLWCHAR *)buffer, (SQLSMALLINT)(length + 1),
                                                  &length));
            }
            string_release_buffer(&recordset->cursor_name, -1, string_wide);
            if (!rs_check(recordset, rc))
                rs_throw(recordset, rc, NULL);
        }
        db_append(text, L" WHERE CURRENT OF ");
        db_append(text, recordset->cursor_name.characters);
    }
    rs_replace_brackets(recordset, text);
    if (recordset->options & rs_first_bulk_add) {
        const SQLRETURN rc = ODBC_RETRY(SQLPrepareW(recordset->hstmt_update, (SQLWCHAR *)text->characters, SQL_NTS));
        if (!rs_check(recordset, rc))
            rs_throw(recordset, rc, recordset->hstmt_update);
    }
}

void MFC_THISCALL MfcRecordsetExecuteUpdateSQL(MfcRecordset *recordset) {
    SQLRETURN rc = (recordset->options & rs_optimize_bulk_add)
                       ? ODBC_RETRY(SQLExecute(recordset->hstmt_update))
                       : ODBC_RETRY(SQLExecDirectW(recordset->hstmt_update, (SQLWCHAR *)recordset->update_sql.characters,
                                                   SQL_NTS));
    if (!rs_check(recordset, rc))
        rs_throw(recordset, rc, recordset->hstmt_update);
    if (rc == SQL_NEED_DATA)
        MfcRecordsetSendLongBinaryData(recordset, recordset->hstmt_update);
    SQLLEN rows = 0;
    rc = SQLRowCount(recordset->hstmt_update, &rows);
    if (!rs_check(recordset, rc) || rows == -1)
        rows = 1;
    if (rows != 1)
        rs_throw(recordset, rows == 0 ? AFX_SQL_ERROR_NO_ROWS_AFFECTED : AFX_SQL_ERROR_MULTIPLE_ROWS_AFFECTED,
                 recordset->hstmt_update);
    string_empty(&recordset->update_sql, string_wide);
}

static void recordset_after_update_call(void *context) {
    MfcRecordset *recordset = context;
    if (recordset->edit_mode == rs_no_mode) {
        if (recordset->current_record >= 0) {
            if (recordset->record_count > 0)
                --recordset->record_count;
            --recordset->current_record;
        }
        recordset->deleted = TRUE;
        MfcRecordsetSetFieldNull(recordset, NULL, TRUE);
    } else if (recordset->edit_mode == rs_add_new) {
        MfcDatabase *database = rs_database(recordset);
        recordset->bof = recordset->eof = FALSE;
        if (database->inc_record_count_on_add && recordset->current_record >= 0) {
            if (recordset->record_count != -1)
                ++recordset->record_count;
            ++recordset->current_record;
        }
        if (recordset->check_cache_for_dirty_fields && recordset->fields)
            MfcRecordsetLoadFields(recordset);
    }
}

// Update／Delete 共用：髒欄位檢查後選 SQLSetPos 或 SQL 文字更新，再調整筆數、列號與編輯狀態。
BOOL MFC_THISCALL MfcRecordsetUpdateInsertDelete(MfcRecordset *recordset) {
    if (recordset->edit_mode == rs_add_new) {
        if (!recordset->appendable)
            rs_throw(recordset, AFX_SQL_ERROR_RECORDSET_READONLY, NULL);
    } else {
        if (!recordset->updatable)
            rs_throw(recordset, AFX_SQL_ERROR_RECORDSET_READONLY, NULL);
        if (recordset->eof || recordset->bof || recordset->deleted)
            rs_throw(recordset, AFX_SQL_ERROR_NO_CURRENT_RECORD, NULL);
    }
    if (recordset->edit_mode != rs_no_mode && !MfcRecordsetIsFieldDirty(recordset, NULL))
        return FALSE;
    if (!recordset->use_update_sql) {
        MfcRecordsetExecuteSetPosUpdate(recordset);
    } else {
        const BOOL fresh = !recordset->hstmt_update;
        MfcRecordsetPrepareUpdateHstmt(recordset);
        BOOL build = TRUE;
        if (recordset->options & rs_optimize_bulk_add) {
            if (!fresh) {
                MfcRecordsetAppendValues(recordset, recordset->hstmt_update, &recordset->update_sql, L",");
                build = FALSE;
            } else {
                recordset->options = (recordset->options & ~(DWORD)rs_optimize_bulk_add) | rs_first_bulk_add;
            }
        }
        if (build)
            MfcRecordsetBuildUpdateSQL(recordset);
        if (recordset->options & rs_first_bulk_add)
            recordset->options = (recordset->options & ~(DWORD)rs_first_bulk_add) | rs_optimize_bulk_add;
        MfcRecordsetExecuteUpdateSQL(recordset);
    }
    MfcException *exception = mfc_call_guarded(recordset_after_update_call, recordset, NULL);
    if (exception)
        MfcExceptionDelete(exception);
    recordset->edit_mode = rs_no_mode;
    if (recordset->check_cache_for_dirty_fields && !(recordset->options & rs_optimize_bulk_add))
        MfcRecordsetSetFieldDirty(recordset, NULL, FALSE);
    return TRUE;
}

BOOL MFC_THISCALL MfcRecordsetUpdate(MfcRecordset *recordset) {
    if (rs_is_multi_row(recordset))
        return FALSE;
    if (recordset->edit_mode != rs_edit && recordset->edit_mode != rs_add_new)
        rs_throw(recordset, AFX_SQL_ERROR_ILLEGAL_MODE, NULL);
    return MfcRecordsetUpdateInsertDelete(recordset);
}

void MFC_THISCALL MfcRecordsetDelete(MfcRecordset *recordset) {
    if (rs_is_multi_row(recordset))
        return;
    if (recordset->edit_mode != rs_no_mode)
        rs_throw(recordset, AFX_SQL_ERROR_ILLEGAL_MODE, NULL);
    MfcRecordsetUpdateInsertDelete(recordset);
}

static const MfcRecordsetVtable recordset_vtable = {
    MFC_SLOT(MfcClassCRecordset), MFC_SLOT(recordset_destroy), MFC_SLOT(MfcDefault_ret_4),
    MFC_SLOT(MfcDefault_ret_0), MFC_SLOT(MfcDefault_ret_4),
    MfcRecordsetOpen, MfcRecordsetClose, MfcRecordsetMove, MfcRecordsetSetRowsetSize, MfcRecordsetCheckRowsetError,
    MfcRecordsetAddNew, MfcRecordsetEdit, MfcRecordsetUpdate, MfcRecordsetDelete, MfcRecordsetRequery,
    MfcRecordsetGetDefaultConnect, (void *)MfcObjectEmptyStringResult, MfcRecordsetOnSetOptions,
    (void *)MfcDefault_ret_4, (void *)MfcDefault_ret_4, (void *)MfcDefault_ret_4, MfcRecordsetCheck,
    MfcRecordsetSetRowsetCurrencyStatus, (void *)MfcDefault_ret_0, MfcRecordsetThrowDBException,
    MfcRecordsetGetLBSize, MfcRecordsetGetLBSize};
