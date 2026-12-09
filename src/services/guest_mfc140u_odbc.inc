// ODBC 家族（一）：CDBException、CDBVariant、CDatabase、AfxThrowDBException 與 AfxGetHENV。
// 版面、vtable 與錯誤語義依 x86 MFC 14；連線、陳述式與診斷一律交給引擎 odbc32（ODBC 2 環境，SQLAllocEnv）。
// 連線字串在物件內只以引擎 DPAPI（CryptProtectData，sandbox 內的虛擬使用者金鑰）加密保存，明文用完即清零。
// CRecordset 與欄位交換在 guest_mfc140u_recordset.inc。
#include <sql.h>
#include <sqlext.h>
#include <wincrypt.h>

#define AFX_SQL_ERROR 1000
#define AFX_SQL_ERROR_FORWARD_ONLY 1002
#define AFX_SQL_ERROR_EMPTY_COLUMN_LIST 1003
#define AFX_SQL_ERROR_ILLEGAL_MODE 1005
#define AFX_SQL_ERROR_MULTIPLE_ROWS_AFFECTED 1006
#define AFX_SQL_ERROR_NO_CURRENT_RECORD 1007
#define AFX_SQL_ERROR_NO_ROWS_AFFECTED 1008
#define AFX_SQL_ERROR_RECORDSET_READONLY 1009
#define AFX_SQL_ERROR_DYNASET_NOT_SUPPORTED 1012
#define AFX_SQL_ERROR_SNAPSHOT_NOT_SUPPORTED 1013
#define AFX_SQL_ERROR_API_CONFORMANCE 1014
#define AFX_SQL_ERROR_SQL_CONFORMANCE 1015
#define AFX_SQL_ERROR_NO_DATA_FOUND 1016
#define AFX_SQL_ERROR_ODBC_V2_REQUIRED 1018
#define AFX_SQL_ERROR_LOCK_MODE_NOT_SUPPORTED 1020
#define AFX_SQL_ERROR_DATA_TRUNCATED 1021
#define AFX_SQL_ERROR_ROW_FETCH 1022
#define AFX_SQL_ERROR_UPDATE_DELETE_FAILED 1024
#define AFX_SQL_ERROR_DYNAMIC_CURSOR_NOT_SUPPORTED 1025
#define AFX_SQL_ERROR_FIELD_NOT_FOUND 1026
#define AFX_SQL_ERROR_BOOKMARKS_NOT_SUPPORTED 1027
#define AFX_SQL_ERROR_BOOKMARKS_NOT_ENABLED 1028
#define AFX_SQL_ERROR_MAX 1029
// AFX_IDP_SQL_*：字串資源 = 錯誤碼 + 61080（guest_mfc140u.rc 的 0xf281..0xf29c）。
#define AFX_SQL_ERROR_STRING_BASE 61080u

// CDatabase::m_dwUpdateOptions。
#define AFX_SQL_SETPOSUPDATES 0x1u
#define AFX_SQL_POSITIONEDSQL 0x2u
#define AFX_SQL_GDBOUND 0x4u

enum { mfc_lock_odbc = 15 };
enum { db_open_exclusive = 1, db_open_read_only = 2, db_use_cursor_lib = 4, db_no_odbc_dialog = 8,
       db_force_odbc_dialog = 0x10 };
enum { dbvt_null, dbvt_bool, dbvt_uchar, dbvt_short, dbvt_long, dbvt_single, dbvt_double, dbvt_date, dbvt_string,
       dbvt_binary, dbvt_astring, dbvt_wstring };

// AFX_ODBC_CALL／AFX_SQL_SYNC：驅動回報仍在執行時重新呼叫同一函式。
#define ODBC_RETRY(call) __extension__({ \
    SQLRETURN odbc_rc_; \
    do \
        odbc_rc_ = (call); \
    while (odbc_rc_ == SQL_STILL_EXECUTING); \
    odbc_rc_; })

typedef struct MfcDatabase MfcDatabase;
typedef struct MfcDatabaseVtable {
    MfcSlot runtime_class, destroy, serialize, assert_valid, dump;
    BOOL (__attribute__((thiscall)) *open)(MfcDatabase *, const WCHAR *, BOOL, BOOL, const WCHAR *, BOOL);
    BOOL (__attribute__((thiscall)) *open_ex)(MfcDatabase *, const WCHAR *, DWORD);
    void (__attribute__((thiscall)) *close)(MfcDatabase *);
    void (__attribute__((thiscall)) *on_set_options)(MfcDatabase *, SQLHSTMT);
    void (__attribute__((thiscall)) *bind_parameters)(MfcDatabase *, SQLHSTMT);
    BOOL (__attribute__((thiscall)) *check)(const MfcDatabase *, int);
    void (__attribute__((thiscall)) *throw_db_exception)(MfcDatabase *, int);
} MfcDatabaseVtable;

struct MfcDatabase {
    const MfcDatabaseVtable *vtable;
    SQLHDBC hdbc;
    BOOL strip_trailing_spaces, inc_record_count_on_add, add_for_update;
    WCHAR id_quote_char;
    MfcString connect;
    DATA_BLOB connect_blob;
    MfcList recordsets;
    int ref_count;
    BOOL updatable, transactions;
    SQLSMALLINT transaction_capable, cursor_commit_behavior, cursor_rollback_behavior;
    DWORD update_options, bookmark_attributes, login_timeout;
    SQLHSTMT hstmt;
    DWORD query_timeout;
};

typedef struct MfcDBException MfcDBException;
typedef struct MfcDBExceptionVtable {
    MfcExceptionVtable base;
    void (__attribute__((thiscall)) *build_error_string)(MfcDBException *, MfcDatabase *, SQLHSTMT, BOOL);
} MfcDBExceptionVtable;

struct MfcDBException {
    MfcException base;
    SQLRETURN ret_code;
    MfcString error, state_native_origin;
};

typedef struct MfcLongBinary MfcLongBinary;
typedef struct MfcDBVariant {
    const MfcSlot *vtable;
    DWORD reserved;
    DWORD type;
    DWORD reserved_value;
    union {
        BOOL boolean;
        unsigned char byte;
        short integer;
        LONG long_value;
        float single;
        double real;
        TIMESTAMP_STRUCT *date;
        MfcString *string;
        MfcLongBinary *binary;
    } value;
} MfcDBVariant;

_Static_assert(sizeof(MfcDatabase) == 104 && offsetof(MfcDatabase, id_quote_char) == 20 &&
               offsetof(MfcDatabase, connect) == 24 && offsetof(MfcDatabase, recordsets) == 36 &&
               offsetof(MfcDatabase, ref_count) == 64 && offsetof(MfcDatabase, transaction_capable) == 76 &&
               offsetof(MfcDatabase, update_options) == 84 && offsetof(MfcDatabase, hstmt) == 96,
               "x86 CDatabase");
_Static_assert(sizeof(MfcDatabaseVtable) == 12 * 4, "CDatabase vtable");
_Static_assert(sizeof(MfcDBException) == 20 && offsetof(MfcDBException, ret_code) == 8 &&
               offsetof(MfcDBException, error) == 12, "x86 CDBException");
_Static_assert(sizeof(MfcDBExceptionVtable) == 9 * 4, "CDBException vtable");
_Static_assert(sizeof(MfcDBVariant) == 24 && offsetof(MfcDBVariant, type) == 8 && offsetof(MfcDBVariant, value) == 16,
               "x86 CDBVariant");

// ---- _AFX_DB_STATE：整個行程共用一個 ODBC 環境，最後一個連線釋放時一併釋放 ----

static SQLHENV db_environment;
static int db_connections;

void *WINAPI AfxGetHENV(void) { return db_environment; }

static BOOL db_starts_with(const WCHAR *text, const WCHAR *prefix) {
    for (; *prefix; ++text, ++prefix) {
        WCHAR left = *text, right = *prefix;
        if (left >= 'a' && left <= 'z')
            left = (WCHAR)(left - 'a' + 'A');
        if (right >= 'a' && right <= 'z')
            right = (WCHAR)(right - 'a' + 'A');
        if (left != right)
            return FALSE;
    }
    return TRUE;
}

static void db_append(MfcString *string, const WCHAR *text) {
    if (text)
        string_append_text(string, text, string_length(text, string_wide), string_wide);
}

static int db_string_length(const MfcString *string) { return string_data(string)->length; }

// ---- CDBException ----

static const MfcDBExceptionVtable db_exception_vtable;

MfcDBException *__attribute__((thiscall)) MfcDBExceptionConstruct(MfcDBException *exception, int code) {
    exception->base.vtable = &db_exception_vtable.base;
    exception->base.auto_delete = TRUE;
    exception->ret_code = (SQLRETURN)code;
    MfcStringInit(&exception->error);
    MfcStringInit(&exception->state_native_origin);
    return exception;
}

void __attribute__((thiscall)) MfcDBExceptionDestruct(MfcDBException *exception) {
    exception->base.vtable = &db_exception_vtable.base;
    MfcStringDestroy(&exception->state_native_origin);
    MfcStringDestroy(&exception->error);
}

static MfcException *__attribute__((thiscall)) db_exception_destroy(MfcException *exception, UINT flags) {
    return object_delete(exception, flags, (MfcObjectDestructor)MfcDBExceptionDestruct, sizeof(MfcDBException));
}

void __attribute__((thiscall)) MfcDBExceptionEmpty(MfcDBException *exception) {
    string_empty(&exception->error, string_wide);
    string_empty(&exception->state_native_origin, string_wide);
}

BOOL __attribute__((thiscall)) MfcDBExceptionGetErrorMessage(const MfcDBException *exception, WCHAR *buffer, UINT size,
                                                            UINT *help) {
    if (!buffer)
        return FALSE;
    if (help)
        *help = 0;
    copy_truncated(buffer, size, exception->error.characters);
    return TRUE;
}

// 逐筆取出 SQLErrorW 診斷：State:<狀態>,Native:<原生碼>,Origin:<訊息開頭的 [廠商][元件] 標記>，
// 其餘訊息文字（略過標記後的一個空白）累加到 m_strError，每筆以換行結尾。
void __attribute__((thiscall)) MfcDBExceptionBuildErrorString(MfcDBException *exception, MfcDatabase *database,
                                                             SQLHSTMT statement, BOOL trace) {
    (void)trace;
    if (!database)
        return;
    for (;;) {
        SQLWCHAR state[SQL_SQLSTATE_SIZE + 1] = {0}, message[SQL_MAX_MESSAGE_LENGTH];
        SQLINTEGER native = 0;
        SQLSMALLINT length = 0;
        const SQLRETURN rc = SQLErrorW(db_environment, database->hdbc, statement, state, &native, message,
                                       SQL_MAX_MESSAGE_LENGTH - 1, &length);
        if (!SQL_SUCCEEDED(rc) || !lstrcmpW((const WCHAR *)state, L"00000"))
            break;
        message[SQL_MAX_MESSAGE_LENGTH - 1] = 0;
        const WCHAR *text = (const WCHAR *)message, *at = text;
        while (*at == '[') {
            const WCHAR *close = at;
            while (*close && *close != ']')
                ++close;
            if (!*close)
                break;
            at = close + 1;
        }
        WCHAR header[64];
        wsprintfW(header, L"%s,Native:%ld,Origin:", (const WCHAR *)state, (long)native);
        db_append(&exception->state_native_origin, L"State:");
        db_append(&exception->state_native_origin, header);
        if (at > text)
            string_append_text(&exception->state_native_origin, text, (int)(at - text), string_wide);
        db_append(&exception->state_native_origin, L"\n");
        if (*at == ' ')
            ++at;
        db_append(&exception->error, at);
        db_append(&exception->error, L"\n");
    }
}

static const MfcDBExceptionVtable db_exception_vtable = {
    {(void *)MfcClassCDBException, db_exception_destroy, exception_serialize, exception_assert_valid, exception_dump,
     (void *)MfcExceptionGetErrorMessage, (void *)MfcDBExceptionGetErrorMessage, MfcExceptionReportError},
    MfcDBExceptionBuildErrorString};

#define MFC_POINTER_TYPE(tag, decorated) \
    static const MfcThrowTypeDescriptor tag##_desc = {.name = decorated}; \
    static const MfcCatchableType tag##_type = {1, &tag##_desc, 0, -1, 0, sizeof(void *), NULL}
MFC_POINTER_TYPE(db_exception, ".PAVCDBException@@");
#undef MFC_POINTER_TYPE
static const MfcCatchableTypes db_exception_types = {4, {&db_exception_type, &exception_type, &object_type, &pointer_type}};
static const MfcThrowInfo db_exception_throw = {.types = &db_exception_types};

static void db_exception_build(MfcDBException *exception, MfcDatabase *database, SQLHSTMT statement, BOOL trace) {
    ((const MfcDBExceptionVtable *)exception->base.vtable)->build_error_string(exception, database, statement, trace);
}

static void __attribute__((noreturn)) db_exception_throw_object(MfcDBException *exception) {
    _CxxThrowException(&exception, &db_exception_throw);
}

// SQL_ERROR 且有連線：收集驅動診斷；MFC 自訂錯誤碼（1001..1028）：載入對應字串資源。
void WINAPI __attribute__((noreturn)) AfxThrowDBException(int code, MfcDatabase *database, SQLHSTMT statement) {
    MfcDBException *exception = MfcDBExceptionConstruct(mfc_allocate(sizeof(*exception)), code);
    const SQLRETURN rc = (SQLRETURN)code;
    if (rc == SQL_ERROR && database) {
        db_exception_build(exception, database, statement, TRUE);
    } else if (rc > AFX_SQL_ERROR && rc < AFX_SQL_ERROR_MAX) {
        if (!string_load_resource(&exception->error, AFX_SQL_ERROR_STRING_BASE + (UINT)rc)) {
            WCHAR text[48];
            wsprintfW(text, L"Database error %d.", (int)rc);
            db_append(&exception->error, text);
        }
    }
    db_exception_throw_object(exception);
}

// ---- CDBVariant ----

void __attribute__((thiscall)) MfcDBVariantClear(MfcDBVariant *variant) {
    switch (variant->type) {
    case dbvt_date:
        MfcOperatorDelete(variant->value.date);
        break;
    case dbvt_string:
    case dbvt_astring:
    case dbvt_wstring:
        if (variant->value.string) {
            MfcStringDestroy(variant->value.string);
            MfcOperatorDelete(variant->value.string);
        }
        break;
    case dbvt_binary:
        object_release(variant->value.binary);
        break;
    default:
        break;
    }
    variant->type = dbvt_null;
}

void __attribute__((thiscall)) MfcDBVariantDestruct(MfcDBVariant *variant) { MfcDBVariantClear(variant); }

static void *__attribute__((thiscall)) db_variant_destroy(MfcDBVariant *variant, UINT flags) {
    return object_delete(variant, flags, (MfcObjectDestructor)MfcDBVariantDestruct, sizeof(*variant));
}

static const MfcSlot db_variant_vtable[] = {MFC_SLOT(db_variant_destroy)};

MfcDBVariant *__attribute__((thiscall)) MfcDBVariantConstruct(MfcDBVariant *variant) {
    variant->vtable = db_variant_vtable;
    variant->type = dbvt_null;
    return variant;
}

// ---- CDatabase：連線字串保護 ----

// 加密保存目前的 m_strConnect；成功後把明文清零並清空。失敗時保留明文（與原版相同）。
static void db_protect_connect(MfcDatabase *database) {
    const int length = db_string_length(&database->connect);
    WCHAR *text = string_prepare(&database->connect, length, string_wide);
    DATA_BLOB input = {(DWORD)(length + 1) * sizeof(WCHAR), (BYTE *)text}, output = {0, NULL};
    if (!CryptProtectData(&input, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &output))
        return;
    if (database->connect_blob.pbData)
        LocalFree(database->connect_blob.pbData);
    database->connect_blob = output;
    SecureZeroMemory(text, (size_t)length * sizeof(WCHAR));
    string_empty(&database->connect, string_wide);
}

static BOOL db_unprotect_connect(const MfcDatabase *database, MfcString *target) {
    if (!database->connect_blob.pbData)
        return FALSE;
    DATA_BLOB input = database->connect_blob, output = {0, NULL};
    if (!CryptUnprotectData(&input, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &output))
        return FALSE;
    const WCHAR *text = (const WCHAR *)output.pbData;
    int length = (int)(output.cbData / sizeof(WCHAR));
    while (length > 0 && !text[length - 1])
        --length;
    string_set(target, text, length, string_wide);
    SecureZeroMemory(output.pbData, output.cbData);
    LocalFree(output.pbData);
    return TRUE;
}

// ---- CDatabase ----

static const MfcDatabaseVtable database_vtable;

static BOOL database_check(const MfcDatabase *database, SQLRETURN rc) {
    return database->vtable->check(database, rc);
}

static void __attribute__((noreturn)) database_throw(MfcDatabase *database, SQLRETURN rc) {
    database->vtable->throw_db_exception(database, rc);
    AfxThrowDBException(rc, database, database->hstmt);
}

MfcDatabase *__attribute__((thiscall)) MfcDatabaseConstruct(MfcDatabase *database) {
    memset(database, 0, sizeof(*database));
    database->vtable = &database_vtable;
    MfcStringInit(&database->connect);
    MfcPtrListConstruct(&database->recordsets, 10);
    database->login_timeout = database->query_timeout = 15;
    return database;
}

void __attribute__((thiscall)) MfcDatabaseFree(MfcDatabase *database);

static void database_free_call(void *database) { MfcDatabaseFree(database); }

void __attribute__((thiscall)) MfcDatabaseDestruct(MfcDatabase *database) {
    database->vtable = &database_vtable;
    MfcException *exception = mfc_call_guarded(database_free_call, database, NULL);
    if (exception)
        MfcExceptionDelete(exception);
    MfcObListDestruct(&database->recordsets);
    MfcStringDestroy(&database->connect);
}

static void *__attribute__((thiscall)) database_destroy(MfcDatabase *database, UINT flags) {
    return object_delete(database, flags, (MfcObjectDestructor)MfcDatabaseDestruct, sizeof(*database));
}

// CheckHstmt（__stdcall 成員）：SQL_SUCCESS、SUCCESS_WITH_INFO 與 NO_DATA 視為成功。
BOOL WINAPI MfcDatabaseCheckHstmt(const MfcDatabase *database, int code, SQLHSTMT statement) {
    (void)database;
    (void)statement;
    const SQLRETURN rc = (SQLRETURN)code;
    return rc == SQL_SUCCESS || rc == SQL_SUCCESS_WITH_INFO || rc == SQL_NO_DATA;
}

BOOL __attribute__((thiscall)) MfcDatabaseCheck(const MfcDatabase *database, int code) {
    return MfcDatabaseCheckHstmt(database, code, NULL);
}

void __attribute__((thiscall)) MfcDatabaseThrowDBException(MfcDatabase *database, int code) {
    AfxThrowDBException(code, database, database->hstmt);
}

typedef struct DatabaseOpenCall {
    MfcDatabase *database;
    MfcString *connect;
    DWORD options;
    BOOL result;
} DatabaseOpenCall;

static void database_open_ex_call(void *context) {
    DatabaseOpenCall *call = context;
    call->result = call->database->vtable->open_ex(call->database, call->connect->characters, call->options);
}

// 連線字串去掉開頭的 "ODBC;"（不分大小寫），有 DSN 時附加 ";DSN=<名稱>"，選項組合後交給虛擬 OpenEx。
BOOL __attribute__((thiscall)) MfcDatabaseOpen(MfcDatabase *database, const WCHAR *dsn, BOOL exclusive, BOOL read_only,
                                             const WCHAR *connect, BOOL use_cursor_lib) {
    MfcString text;
    string_init_text(&text, connect);
    if (db_starts_with(text.characters, L"ODBC;")) {
        const int length = db_string_length(&text);
        string_set(&text, (const WCHAR *)text.characters + 5, length - 5, string_wide);
    }
    if (dsn && *dsn) {
        db_append(&text, L";DSN=");
        db_append(&text, dsn);
    }
    DatabaseOpenCall call = {database, &text,
                             (exclusive ? db_open_exclusive : 0u) | (read_only ? db_open_read_only : 0u) |
                                 (use_cursor_lib ? db_use_cursor_lib : 0u),
                             FALSE};
    const void *info = NULL;
    MfcException *exception = mfc_call_guarded(database_open_ex_call, &call, &info);
    MfcStringDestroy(&text);
    if (exception)
        mfc_rethrow(exception, info);
    return call.result;
}

void __attribute__((thiscall)) MfcDatabaseAllocConnect(MfcDatabase *database, DWORD options) {
    if (database->hdbc)
        return;
    AfxLockGlobals(mfc_lock_odbc);
    if (!db_environment && SQLAllocEnv(&db_environment) != SQL_SUCCESS) {
        db_environment = NULL;
        AfxUnlockGlobals(mfc_lock_odbc);
        AfxThrowMemoryException();
    }
    const SQLRETURN rc = SQLAllocConnect(db_environment, &database->hdbc);
    if (!database_check(database, rc)) {
        database->hdbc = NULL;
        AfxUnlockGlobals(mfc_lock_odbc);
        database_throw(database, rc);
    }
    ++db_connections;
    AfxUnlockGlobals(mfc_lock_odbc);
    SQLSetConnectAttrW(database->hdbc, SQL_LOGIN_TIMEOUT, (SQLPOINTER)(uintptr_t)database->login_timeout, 0);
    if (!database->updatable)
        SQLSetConnectAttrW(database->hdbc, SQL_ACCESS_MODE, (SQLPOINTER)SQL_MODE_READ_ONLY, 0);
    if (options & db_use_cursor_lib) {
        SQLSetConnectAttrW(database->hdbc, SQL_ODBC_CURSORS, (SQLPOINTER)SQL_CUR_USE_ODBC, 0);
        database->inc_record_count_on_add = TRUE;
    }
}

void __attribute__((thiscall)) MfcDatabaseFree(MfcDatabase *database);

// SQLDriverConnectW：對話框擁有者取目前的安全擁有者視窗（無則桌面），呼叫期間停用的頂層視窗事後重新啟用。
BOOL __attribute__((thiscall)) MfcDatabaseConnect(MfcDatabase *database, DWORD options) {
    HWND top = NULL, owner = MfcWindowGetSafeOwnerHandle(NULL, &top);
    if (!owner)
        owner = GetDesktopWindow();
    if (!db_string_length(&database->connect) && db_unprotect_connect(database, &database->connect)) {
        LocalFree(database->connect_blob.pbData);
        database->connect_blob = (DATA_BLOB){0, NULL};
    }
    SQLUSMALLINT completion = SQL_DRIVER_COMPLETE;
    if (options & db_no_odbc_dialog)
        completion = SQL_DRIVER_NOPROMPT;
    else if (options & db_force_odbc_dialog)
        completion = SQL_DRIVER_PROMPT;
    SQLWCHAR output[1024];
    SQLSMALLINT length = 0;
    output[0] = 0;
    const SQLRETURN rc = ODBC_RETRY(SQLDriverConnectW(database->hdbc, owner, (SQLWCHAR *)database->connect.characters,
                                                      SQL_NTS, output, ARRAYSIZE(output), &length, completion));
    if (top)
        EnableWindow(top, TRUE);
    if (rc == SQL_NO_DATA) {
        SecureZeroMemory(output, sizeof(output));
        MfcDatabaseFree(database);
        return FALSE;
    }
    if (!database_check(database, rc)) {
        SecureZeroMemory(output, sizeof(output));
        database_throw(database, rc);
    }
    output[ARRAYSIZE(output) - 1] = 0;
    string_set(&database->connect, L"ODBC;", 5, string_wide);
    db_append(&database->connect, (const WCHAR *)output);
    SecureZeroMemory(output, sizeof(output));
    db_protect_connect(database);
    return TRUE;
}

void __attribute__((thiscall)) MfcDatabaseVerifyConnect(MfcDatabase *database) {
    SQLSMALLINT conformance = 0, length = 0;
    SQLRETURN rc = SQLGetInfoW(database->hdbc, SQL_ODBC_API_CONFORMANCE, &conformance, sizeof(conformance), &length);
    if (!database_check(database, rc))
        database_throw(database, rc);
    if (conformance < SQL_OAC_LEVEL1)
        database_throw(database, AFX_SQL_ERROR_API_CONFORMANCE);
    rc = SQLGetInfoW(database->hdbc, SQL_ODBC_SQL_CONFORMANCE, &conformance, sizeof(conformance), &length);
    if (!database_check(database, rc))
        database_throw(database, rc);
    if (conformance < SQL_OSC_MINIMUM)
        database_throw(database, AFX_SQL_ERROR_SQL_CONFORMANCE);
}

static BOOL db_info_dword(MfcDatabase *database, SQLUSMALLINT type, DWORD *value) {
    SQLSMALLINT length = 0;
    *value = 0;
    return database_check(database, SQLGetInfoW(database->hdbc, type, value, sizeof(*value), &length));
}

static BOOL db_info_word(MfcDatabase *database, SQLUSMALLINT type, SQLSMALLINT *value) {
    SQLSMALLINT length = 0;
    *value = 0;
    return database_check(database, SQLGetInfoW(database->hdbc, type, value, sizeof(*value), &length));
}

void __attribute__((thiscall)) MfcDatabaseGetConnectInfo(MfcDatabase *database) {
    DWORD value = 0;
    database->update_options = 0;
    if (db_info_dword(database, SQL_POS_OPERATIONS, &value) &&
        (value & (SQL_POS_UPDATE | SQL_POS_DELETE | SQL_POS_ADD)) == (SQL_POS_UPDATE | SQL_POS_DELETE | SQL_POS_ADD))
        database->update_options |= AFX_SQL_SETPOSUPDATES;
    if (db_info_dword(database, SQL_POSITIONED_STATEMENTS, &value) &&
        (value & (SQL_PS_POSITIONED_DELETE | SQL_PS_POSITIONED_UPDATE)) ==
            (SQL_PS_POSITIONED_DELETE | SQL_PS_POSITIONED_UPDATE))
        database->update_options |= AFX_SQL_POSITIONEDSQL;
    SQLSMALLINT word = 0;
    if (db_info_word(database, SQL_TXN_CAPABLE, &word)) {
        database->transaction_capable = word;
        database->transactions = word != SQL_TC_NONE;
    }
    database->cursor_commit_behavior = db_info_word(database, SQL_CURSOR_COMMIT_BEHAVIOR, &word) ? word : -1;
    database->cursor_rollback_behavior = db_info_word(database, SQL_CURSOR_ROLLBACK_BEHAVIOR, &word) ? word : -1;
    if (db_info_dword(database, SQL_BOOKMARK_PERSISTENCE, &value))
        database->bookmark_attributes = value;
    if (db_info_dword(database, SQL_GETDATA_EXTENSIONS, &value) && (value & SQL_GD_BOUND))
        database->update_options |= AFX_SQL_GDBOUND;
    WCHAR text[4] = {0};
    SQLSMALLINT length = 0;
    if (database->updatable) {
        const SQLRETURN rc = SQLGetInfoW(database->hdbc, SQL_DATA_SOURCE_READ_ONLY, text, sizeof(text), &length);
        database->updatable = database_check(database, rc) && length == sizeof(WCHAR) && text[0] == 'N';
    } else {
        SQLSetConnectAttrW(database->hdbc, SQL_ACCESS_MODE, (SQLPOINTER)SQL_MODE_READ_ONLY, 0);
    }
    text[0] = 0;
    const SQLRETURN rc = SQLGetInfoW(database->hdbc, SQL_IDENTIFIER_QUOTE_CHAR, text, 2 * sizeof(WCHAR), &length);
    database->id_quote_char = database_check(database, rc) && length == sizeof(WCHAR) ? text[0] : L'"';
}

typedef struct DatabaseConnectCall {
    MfcDatabase *database;
    DWORD options;
    BOOL result;
} DatabaseConnectCall;

static void database_connect_call(void *context) {
    DatabaseConnectCall *call = context;
    MfcDatabaseAllocConnect(call->database, call->options);
    if (!MfcDatabaseConnect(call->database, call->options))
        return;
    MfcDatabaseVerifyConnect(call->database);
    MfcDatabaseGetConnectInfo(call->database);
    call->result = TRUE;
}

BOOL __attribute__((thiscall)) MfcDatabaseOpenEx(MfcDatabase *database, const WCHAR *connect, DWORD options) {
    if ((options & (db_no_odbc_dialog | db_force_odbc_dialog)) == (db_no_odbc_dialog | db_force_odbc_dialog))
        AfxThrowInvalidArgException();
    database->updatable = !(options & db_open_read_only);
    string_set(&database->connect, connect, connect ? string_length(connect, string_wide) : 0, string_wide);
    db_protect_connect(database);
    DatabaseConnectCall call = {database, options, FALSE};
    const void *info = NULL;
    MfcException *exception = mfc_call_guarded(database_connect_call, &call, &info);
    if (exception) {
        MfcDatabaseFree(database);
        mfc_rethrow(exception, info);
    }
    return call.result;
}

typedef struct MfcRecordset MfcRecordset;
static void recordset_close_virtual(MfcRecordset *recordset);
static void recordset_forget_database(MfcRecordset *recordset);

// 先關閉仍掛在這個連線上的記錄集（各自從清單移除），再中斷並釋放連線控制代碼。
void __attribute__((thiscall)) MfcDatabaseClose(MfcDatabase *database) {
    AfxLockGlobals(mfc_lock_odbc);
    while (database->recordsets.head) {
        MfcRecordset *recordset = database->recordsets.head->data;
        recordset_close_virtual(recordset);
        recordset_forget_database(recordset);
    }
    AfxUnlockGlobals(mfc_lock_odbc);
    if (database->hdbc) {
        SQLDisconnect(database->hdbc);
        SQLFreeConnect(database->hdbc);
        database->hdbc = NULL;
        AfxLockGlobals(mfc_lock_odbc);
        --db_connections;
        AfxUnlockGlobals(mfc_lock_odbc);
    }
}

static void database_close_call(void *database) {
    MfcDatabase *self = database;
    self->vtable->close(self);
}

void __attribute__((thiscall)) MfcDatabaseFree(MfcDatabase *database) {
    MfcException *exception = mfc_call_guarded(database_close_call, database, NULL);
    if (exception)
        MfcExceptionDelete(exception);
    if (database->connect_blob.pbData) {
        LocalFree(database->connect_blob.pbData);
        database->connect_blob = (DATA_BLOB){0, NULL};
    }
    AfxLockGlobals(mfc_lock_odbc);
    if (db_environment && !db_connections) {
        SQLFreeEnv(db_environment);
        db_environment = NULL;
    }
    AfxUnlockGlobals(mfc_lock_odbc);
}

void __attribute__((thiscall)) MfcDatabaseOnSetOptions(MfcDatabase *database, SQLHSTMT statement) {
    if (database->query_timeout == (DWORD)-1)
        return;
    const SQLRETURN rc = SQLSetStmtAttrW(statement, SQL_QUERY_TIMEOUT, (SQLPOINTER)(uintptr_t)database->query_timeout, 0);
    if (!database_check(database, rc))
        database->query_timeout = (DWORD)-1;
}

typedef struct DatabaseExecuteCall {
    MfcDatabase *database;
    SQLHSTMT statement;
    const WCHAR *sql;
} DatabaseExecuteCall;

static void database_execute_call(void *context) {
    DatabaseExecuteCall *call = context;
    MfcDatabase *database = call->database;
    SQLHSTMT statement = call->statement;
    database->vtable->on_set_options(database, statement);
    database->vtable->bind_parameters(database, statement);
    SQLRETURN rc = ODBC_RETRY(SQLExecDirectW(statement, (SQLWCHAR *)call->sql, SQL_NTS));
    if (!MfcDatabaseCheckHstmt(database, rc, statement))
        AfxThrowDBException(rc, database, statement);
    do {
        SQLSMALLINT columns = 0;
        rc = ODBC_RETRY(SQLNumResultCols(statement, &columns));
        if (!MfcDatabaseCheckHstmt(database, rc, statement))
            AfxThrowDBException(rc, database, statement);
        if (columns) {
            do {
                rc = ODBC_RETRY(SQLFetch(statement));
                if (!MfcDatabaseCheckHstmt(database, rc, statement))
                    AfxThrowDBException(rc, database, statement);
            } while (rc != SQL_NO_DATA);
        }
        rc = ODBC_RETRY(SQLMoreResults(statement));
        if (!MfcDatabaseCheckHstmt(database, rc, statement))
            AfxThrowDBException(rc, database, statement);
    } while (rc != SQL_NO_DATA);
}

// 執行不取回資料的 SQL：所有結果集逐一讀完；失敗時取消並釋放陳述式後重新擲出。
void __attribute__((thiscall)) MfcDatabaseExecuteSQL(MfcDatabase *database, const WCHAR *sql) {
    if (!sql)
        AfxThrowInvalidArgException();
    SQLHSTMT statement = NULL;
    const SQLRETURN rc = SQLAllocStmt(database->hdbc, &statement);
    if (!MfcDatabaseCheckHstmt(database, rc, statement))
        AfxThrowDBException(rc, database, statement);
    DatabaseExecuteCall call = {database, statement, sql};
    const void *info = NULL;
    MfcException *exception = mfc_call_guarded(database_execute_call, &call, &info);
    if (exception) {
        SQLCancel(statement);
        SQLFreeStmt(statement, SQL_DROP);
        mfc_rethrow(exception, info);
    }
    SQLFreeStmt(statement, SQL_DROP);
}

BOOL __attribute__((thiscall)) MfcDatabaseBeginTrans(MfcDatabase *database) {
    if (!database->transactions)
        return FALSE;
    return database_check(database, SQLSetConnectAttrW(database->hdbc, SQL_AUTOCOMMIT, (SQLPOINTER)SQL_AUTOCOMMIT_OFF, 0));
}

static BOOL database_end_transaction(MfcDatabase *database, SQLUSMALLINT kind) {
    const BOOL result = database_check(database, SQLTransact(db_environment, database->hdbc, kind));
    SQLSetConnectAttrW(database->hdbc, SQL_AUTOCOMMIT, (SQLPOINTER)SQL_AUTOCOMMIT_ON, 0);
    return result;
}

BOOL __attribute__((thiscall)) MfcDatabaseCommitTrans(MfcDatabase *database) {
    return database_end_transaction(database, SQL_COMMIT);
}

BOOL __attribute__((thiscall)) MfcDatabaseRollback(MfcDatabase *database) {
    return database_end_transaction(database, SQL_ROLLBACK);
}

void __attribute__((thiscall)) MfcDatabaseCancel(MfcDatabase *database) { SQLCancel(database->hstmt); }

MfcString *__attribute__((thiscall)) MfcDatabaseGetConnect(const MfcDatabase *database, MfcString *result) {
    MfcStringInit(result);
    if (db_string_length(&database->connect))
        string_assign(result, &database->connect, string_wide);
    else
        db_unprotect_connect(database, result);
    return result;
}

MfcString *__attribute__((thiscall)) MfcDatabaseGetDatabaseName(const MfcDatabase *database, MfcString *result) {
    MfcStringInit(result);
    SQLSMALLINT length = 0;
    SQLRETURN rc = SQLGetInfoW(database->hdbc, SQL_DATABASE_NAME, NULL, 0, &length);
    if (!database_check(database, rc) || length < 0)
        return result;
    const int characters = length / (int)sizeof(WCHAR);
    WCHAR *buffer = string_prepare(result, characters + 1, string_wide);
    rc = SQLGetInfoW(database->hdbc, SQL_DATABASE_NAME, buffer, (SQLSMALLINT)((characters + 1) * sizeof(WCHAR)), &length);
    if (database_check(database, rc)) {
        string_release_buffer(result, -1, string_wide);
    } else {
        string_set_length(result, 0, string_wide);
        string_empty(result, string_wide);
    }
    return result;
}

// 就地改寫：字面字串外的 [ 與 ] 換成驅動的識別字引號，[[ 與 ]] 各縮成一個字元。
void __attribute__((thiscall)) MfcDatabaseReplaceBrackets(MfcDatabase *database, WCHAR *sql) {
    if (!sql)
        return;
    BOOL literal = FALSE;
    WCHAR *out = sql;
    for (const WCHAR *in = sql; *in;) {
        const WCHAR character = *in;
        if (character == '\'') {
            literal = !literal;
            *out++ = *in++;
        } else if (!literal && (character == '[' || character == ']')) {
            if (in[1] == character) {
                *out++ = character;
                in += 2;
            } else {
                *out++ = database->id_quote_char;
                ++in;
            }
        } else {
            *out++ = *in++;
        }
    }
    *out = 0;
}

static const MfcDatabaseVtable database_vtable = {
    MFC_SLOT(MfcClassCDatabase), MFC_SLOT(database_destroy), MFC_SLOT(MfcDefault_ret_4), MFC_SLOT(MfcDefault_ret_0),
    MFC_SLOT(MfcDefault_ret_4), MfcDatabaseOpen, MfcDatabaseOpenEx, MfcDatabaseClose, MfcDatabaseOnSetOptions,
    (void *)MfcDefault_ret_4, MfcDatabaseCheck, MfcDatabaseThrowDBException};
