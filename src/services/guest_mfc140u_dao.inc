#include "mfc140u_dao_abi.h"

typedef struct MfcDaoErrorInfo {
    const void *vtable;
    LONG number;
    MfcString source, description, help_file;
    DWORD help_context;
} MfcDaoErrorInfo;

typedef struct MfcDaoException {
    MfcException base;
    MfcDaoErrorInfo *properties;
    HRESULT result;
    int code;
    IErrorInfo *error_info;
    IUnknown *errors;
} MfcDaoException;

_Static_assert(sizeof(MfcDaoException) == 28 && offsetof(MfcDaoException, result) == 12 &&
               offsetof(MfcDaoException, code) == 16, "x86 CDaoException");
_Static_assert(sizeof(MfcDaoErrorInfo) == 24 && offsetof(MfcDaoErrorInfo, help_context) == 20, "x86 CDaoErrorInfo");

enum {
    dao_info_primary = 1,
    dao_info_secondary = 2,
    dao_info_all = 4,
    dao_owned_database = 2,
    dao_owned_workspace = 1,
};

static const MfcDaoDatabaseVtable dao_database_vtable;
static const MfcDaoRecordsetVtable dao_recordset_vtable;

#define DAO_RELEASE(value) do { \
    if (value) { \
        __typeof__(value) object = (value); \
        (value) = NULL; \
        object->lpVtbl->Release(object); \
    } \
} while (0)

static const MfcRuntimeClass *__attribute__((thiscall)) dao_exception_class(const MfcException *exception) {
    (void)exception;
    return &mfc_class_CDaoException;
}

static void dao_exception_clear(MfcDaoException *exception) {
    if (exception->properties) {
        MfcDaoErrorInfo *info = exception->properties;
        exception->properties = NULL;
        MfcStringDestroy(&info->help_file);
        MfcStringDestroy(&info->description);
        MfcStringDestroy(&info->source);
        HeapFree(state_heap, 0, info);
    }
    DAO_RELEASE(exception->error_info);
    DAO_RELEASE(exception->errors);
}

static MfcException *__attribute__((thiscall)) dao_exception_delete(MfcException *base, UINT flags) {
    MfcDaoException *exception = (MfcDaoException *)base;
    dao_exception_clear(exception);
    if ((flags & 1) && base->auto_delete)
        HeapFree(state_heap, 0, exception);
    return base;
}

static BOOL __attribute__((thiscall)) dao_error_message(const MfcException *base, WCHAR *buffer, UINT size, UINT *help) {
    const MfcDaoException *exception = (const MfcDaoException *)base;
    if (help)
        *help = 0;
    if (!buffer || !size)
        return FALSE;
    if (exception->properties && MfcStringGetLength(&exception->properties->description)) {
        lstrcpynW(buffer, exception->properties->description.characters, (int)size);
        if (help)
            *help = exception->properties->help_context;
        return TRUE;
    }
    BSTR description = NULL;
    IErrorInfo *info = exception->error_info;
    if (info && SUCCEEDED(info->lpVtbl->GetDescription(info, &description)) && SysStringLen(description)) {
        lstrcpynW(buffer, description, (int)size);
        if (help)
            info->lpVtbl->GetHelpContext(info, (DWORD *)help);
        SysFreeString(description);
        return TRUE;
    }
    SysFreeString(description);
    if (exception_message((DWORD)exception->result, buffer, size, help))
        return TRUE;
    lstrcpynW(buffer, L"Data access operation failed.", (int)size);
    return TRUE;
}

static const MfcExceptionVtable dao_exception_vtable = {
    dao_exception_class, dao_exception_delete, exception_serialize, exception_assert_valid, exception_dump,
    dao_error_message, dao_error_message, MfcExceptionReportError,
};

MfcDaoException *__attribute__((thiscall)) MfcDaoExceptionInit(MfcDaoException *exception) {
    *exception = (MfcDaoException){.base = {&dao_exception_vtable, TRUE}};
    return exception;
}

void __attribute__((thiscall)) MfcDaoExceptionDestroy(MfcDaoException *exception) {
    dao_exception_clear(exception);
}

short __attribute__((thiscall)) MfcDaoExceptionGetErrorCount(const MfcDaoException *exception) {
    return exception->error_info ? 1 : 0;
}

void __attribute__((thiscall)) MfcDaoExceptionGetErrorInfo(MfcDaoException *exception, int index) {
    if (index != 0 || !exception->error_info)
        AfxThrowInvalidArgException();
    if (exception->properties)
        return;
    MfcDaoErrorInfo *properties = HeapAlloc(state_heap, HEAP_ZERO_MEMORY, sizeof(*properties));
    if (!properties)
        AfxThrowMemoryException();
    properties->number = HRESULT_CODE(exception->result);
    exception->properties = properties;
    MfcStringInit(&properties->source);
    MfcStringInit(&properties->description);
    MfcStringInit(&properties->help_file);
    IErrorInfo *info = exception->error_info;
    BSTR text = NULL;
#define DAO_COPY_ERROR_TEXT(member, field) do { \
    if (SUCCEEDED(info->lpVtbl->member(info, &text))) \
        string_set(&properties->field, text, (int)SysStringLen(text), string_wide); \
    SysFreeString(text); \
    text = NULL; \
} while (0)
    DAO_COPY_ERROR_TEXT(GetSource, source);
    DAO_COPY_ERROR_TEXT(GetDescription, description);
    DAO_COPY_ERROR_TEXT(GetHelpFile, help_file);
#undef DAO_COPY_ERROR_TEXT
    info->lpVtbl->GetHelpContext(info, &properties->help_context);
}

void WINAPI __attribute__((noreturn)) AfxThrowDaoException(int code, HRESULT result) {
    MfcDaoException *exception = HeapAlloc(state_heap, 0, sizeof(*exception));
    if (!exception)
        AfxThrowMemoryException();
    MfcDaoExceptionInit(exception);
    exception->code = code;
    exception->result = result;
    if (FAILED(result))
        GetErrorInfo(0, &exception->error_info);
    _CxxThrowException(&exception, &dao_throw);
}

void WINAPI AfxDaoCheck(HRESULT result, const char *expression, const char *file, int line, int code, BOOL ignore) {
    (void)expression;
    (void)file;
    (void)line;
    if (result == E_OUTOFMEMORY)
        AfxThrowMemoryException();
    if (FAILED(result) && !ignore)
        AfxThrowDaoException(code, result);
}

static void dao_check(HRESULT result) { AfxDaoCheck(result, NULL, NULL, 0, 0, FALSE); }

static VARIANT dao_number(LONG value) {
    VARIANT argument = {.vt = VT_I4, .lVal = value};
    return argument;
}

static VARIANT dao_boolean(BOOL value) {
    VARIANT argument = {.vt = VT_BOOL, .boolVal = value ? VARIANT_TRUE : VARIANT_FALSE};
    return argument;
}

static VARIANT dao_missing(void) {
    VARIANT argument = {.vt = VT_ERROR, .scode = DISP_E_PARAMNOTFOUND};
    return argument;
}

typedef struct MfcDaoKey { LPCWSTR name; int index; } MfcDaoKey;

static HRESULT dao_key_variant(MfcDaoKey key, VARIANT *variant) {
    if (!key.name) {
        *variant = dao_number(key.index);
        return S_OK;
    }
    BSTR name = SysAllocString(key.name);
    if (!name)
        return E_OUTOFMEMORY;
    *variant = (VARIANT){.vt = VT_BSTR, .bstrVal = name};
    return S_OK;
}

static DAODatabase *dao_database_provider(const MfcDaoDatabase *database) {
    if (!database || !database->provider)
        AfxThrowDaoException(0, E_UNEXPECTED);
    return database->provider;
}

static DAORecordset *dao_recordset_provider(const MfcDaoRecordset *recordset) {
    if (!recordset || !recordset->provider)
        AfxThrowDaoException(0, E_UNEXPECTED);
    return recordset->provider;
}

static const MfcRuntimeClass *__attribute__((thiscall)) dao_database_class(const MfcDaoDatabase *database) {
    (void)database;
    return &mfc_class_CDaoDatabase;
}

static const MfcRuntimeClass *__attribute__((thiscall)) dao_recordset_class(const MfcDaoRecordset *recordset) {
    (void)recordset;
    return &mfc_class_CDaoRecordset;
}

MfcDaoDatabase *__attribute__((thiscall)) MfcDaoDatabaseInit(MfcDaoDatabase *database, MfcDaoWorkspace *workspace) {
    mfc_zero(database, sizeof(*database));
    database->vtable = &dao_database_vtable;
    database->workspace = workspace;
    MfcMapPtrToPtrConstruct(&database->open_querydefs, 10);
    MfcMapPtrToPtrConstruct(&database->open_tabledefs, 10);
    MfcMapPtrToPtrConstruct(&database->open_recordsets, 10);
    return database;
}

MfcDaoRecordset *__attribute__((thiscall)) MfcDaoRecordsetInit(MfcDaoRecordset *recordset, MfcDaoDatabase *database) {
    mfc_zero(recordset, sizeof(*recordset));
    recordset->vtable = &dao_recordset_vtable;
    recordset->database = database;
    recordset->default_check_cache = TRUE;
    recordset->default_type = dbOpenDynaset;
    MfcStringInit(&recordset->filter);
    MfcStringInit(&recordset->sort);
    MfcStringInit(&recordset->sql);
    MfcStringInit(&recordset->source);
    MfcStringInit(&recordset->applied_filter);
    MfcStringInit(&recordset->applied_sort);
    return recordset;
}

static HRESULT dao_close_recordset(MfcDaoRecordset *recordset) {
    HRESULT result = S_OK;
    if (recordset->database)
        MfcPointerMapRemoveKey(&recordset->database->open_recordsets, recordset);
    DAO_RELEASE(recordset->indexes);
    DAO_RELEASE(recordset->fields);
    if (recordset->provider) {
        DAORecordset *provider = recordset->provider;
        recordset->provider = NULL;
        result = provider->lpVtbl->Close(provider);
        provider->lpVtbl->Release(provider);
    }
    recordset->open = recordset->appendable = recordset->scrollable = recordset->deleted = FALSE;
    return result;
}

void __attribute__((thiscall)) MfcDaoRecordsetClose(MfcDaoRecordset *recordset) {
    dao_check(dao_close_recordset(recordset));
}

static HRESULT dao_close_database(MfcDaoDatabase *database) {
    HRESULT result = S_OK;
    while (database->open_recordsets.count) {
        POSITION position = MFC_BEFORE_START;
        void *key, *value;
        MfcPointerMapGetNextAssoc(&database->open_recordsets, &position, &key, &value);
        const HRESULT closed = dao_close_recordset(value);
        if (SUCCEEDED(result) && FAILED(closed))
            result = closed;
    }
    DAO_RELEASE(database->records);
    DAO_RELEASE(database->relations);
    DAO_RELEASE(database->queries);
    DAO_RELEASE(database->tables);
    if (database->provider) {
        DAODatabase *provider = database->provider;
        database->provider = NULL;
        const HRESULT closed = provider->lpVtbl->Close(provider);
        provider->lpVtbl->Release(provider);
        if (SUCCEEDED(result))
            result = closed;
    }
    database->open = FALSE;
    return result;
}

void __attribute__((thiscall)) MfcDaoDatabaseClose(MfcDaoDatabase *database) {
    dao_check(dao_close_database(database));
}

void __attribute__((thiscall)) MfcDaoDatabaseDestroy(MfcDaoDatabase *database) {
    (void)dao_close_database(database);
    MfcScalarMapRemoveAll(&database->open_querydefs);
    MfcScalarMapRemoveAll(&database->open_tabledefs);
    MfcScalarMapRemoveAll(&database->open_recordsets);
    if (database->status & dao_owned_workspace) {
        DAO_RELEASE(database->workspace->provider);
        free(database->workspace);
        database->workspace = NULL;
    }
    database->status = 0;
}

void __attribute__((thiscall)) MfcDaoRecordsetDestroy(MfcDaoRecordset *recordset) {
    (void)dao_close_recordset(recordset);
    if (recordset->status & dao_owned_database) {
        MfcDaoDatabaseDestroy(recordset->database);
        free(recordset->database);
    }
    recordset->database = NULL;
    MfcStringDestroy(&recordset->applied_sort);
    MfcStringDestroy(&recordset->applied_filter);
    MfcStringDestroy(&recordset->source);
    MfcStringDestroy(&recordset->sql);
    MfcStringDestroy(&recordset->sort);
    MfcStringDestroy(&recordset->filter);
}

static void *__attribute__((thiscall)) dao_database_delete(MfcDaoDatabase *database, UINT flags) {
    return object_delete(database, flags, (MfcObjectDestructor)MfcDaoDatabaseDestroy, sizeof(*database));
}

static void *__attribute__((thiscall)) dao_recordset_delete(MfcDaoRecordset *recordset, UINT flags) {
    return object_delete(recordset, flags, (MfcObjectDestructor)MfcDaoRecordsetDestroy, sizeof(*recordset));
}

static HRESULT dao_default_workspace(DAOWorkspace **out) {
    static const GUID clsid = {0x00000100, 0, 0x0010, {0x80, 0, 0, 0xaa, 0, 0x6d, 0x2e, 0xa4}};
    static const GUID iid = {0x00000021, 0, 0x0010, {0x80, 0, 0, 0xaa, 0, 0x6d, 0x2e, 0xa4}};
    DAODBEngine *engine = NULL;
    DAOWorkspaces *workspaces = NULL;
    HRESULT result = CoCreateInstance(&clsid, NULL, CLSCTX_INPROC_SERVER, &iid, (void **)&engine);
    if (SUCCEEDED(result))
        result = engine->lpVtbl->get_Workspaces(engine, &workspaces);
    if (SUCCEEDED(result) && workspaces)
        result = workspaces->lpVtbl->get_Item(workspaces, dao_number(0), out);
    DAO_RELEASE(workspaces);
    DAO_RELEASE(engine);
    return SUCCEEDED(result) && !*out ? E_UNEXPECTED : result;
}

static HRESULT dao_workspace(MfcDaoDatabase *database, DAOWorkspace **out) {
    if (database->workspace) {
        *out = database->workspace->provider;
        if (*out)
            (*out)->lpVtbl->AddRef(*out);
        return *out ? S_OK : E_UNEXPECTED;
    }
    return dao_default_workspace(out);
}

static HRESULT dao_database_open(MfcDaoDatabase *database, LPCWSTR path, BOOL exclusive, BOOL read_only,
                                LPCWSTR connect, int options, BOOL create) {
    if (!path)
        return E_INVALIDARG;
    if (database->provider)
        return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
    DAOWorkspace *workspace = NULL;
    HRESULT result = dao_workspace(database, &workspace);
    if (FAILED(result))
        return result;
    BSTR name = SysAllocString(path);
    BSTR connection = SysAllocString(connect ? connect : L"");
    DAODatabase *opened = NULL;
    if (!name || !connection)
        result = E_OUTOFMEMORY;
    else if (create)
        result = workspace->lpVtbl->CreateDatabase(workspace, name, connection, dao_number(options), &opened);
    else {
        VARIANT connect_arg = {.vt = VT_BSTR, .bstrVal = connection};
        result = workspace->lpVtbl->OpenDatabase(workspace, name, dao_boolean(exclusive), dao_boolean(read_only), connect_arg, &opened);
    }
    SysFreeString(connection);
    SysFreeString(name);
    if (SUCCEEDED(result) && !opened)
        result = E_UNEXPECTED;
    if (SUCCEEDED(result) && !database->workspace) {
        database->workspace = calloc(1, sizeof(*database->workspace));
        if (database->workspace) {
            database->workspace->provider = workspace;
            workspace = NULL;
            database->status |= dao_owned_workspace;
        } else {
            result = E_OUTOFMEMORY;
        }
    }
    DAO_RELEASE(workspace);
    if (SUCCEEDED(result)) {
        database->provider = opened;
        database->open = TRUE;
    } else if (opened) {
        opened->lpVtbl->Close(opened);
        DAO_RELEASE(opened);
    }
    return result;
}

void __attribute__((thiscall)) MfcDaoDatabaseOpen(MfcDaoDatabase *database, LPCWSTR path, BOOL exclusive,
                                                 BOOL read_only, LPCWSTR connect) {
    dao_check(dao_database_open(database, path, exclusive, read_only, connect, 0, FALSE));
}

void __attribute__((thiscall)) MfcDaoDatabaseCreate(MfcDaoDatabase *database, LPCWSTR path, LPCWSTR locale, int options) {
    dao_check(dao_database_open(database, path, FALSE, FALSE, locale, options, TRUE));
}

static void __attribute__((thiscall)) dao_database_error(MfcDaoDatabase *database, int code) {
    (void)database;
    AfxThrowDaoException(code, E_FAIL);
}

static const MfcDaoDatabaseVtable dao_database_vtable = {
    .runtime_class = dao_database_class, .destroy = dao_database_delete, .create = MfcDaoDatabaseCreate,
    .open = MfcDaoDatabaseOpen, .close = MfcDaoDatabaseClose, .throw_error = dao_database_error,
};

static HRESULT dao_init_fields(MfcDaoRecordset *recordset) {
    if (recordset->fields)
        return S_OK;
    DAORecordset *provider = dao_recordset_provider(recordset);
    DAOFields *fields = NULL;
    HRESULT result = provider->lpVtbl->get_Fields(provider, &fields);
    if (SUCCEEDED(result) && fields)
        recordset->fields = fields;
    else {
        DAO_RELEASE(fields);
        if (SUCCEEDED(result))
            result = E_UNEXPECTED;
    }
    return result;
}

void __attribute__((thiscall)) MfcDaoRecordsetInitFields(MfcDaoRecordset *recordset) {
    dao_check(dao_init_fields(recordset));
}

void __attribute__((thiscall)) MfcDaoDatabaseInitTables(MfcDaoDatabase *database) {
    if (!database->tables) {
        DAODatabase *provider = dao_database_provider(database);
        DAOTableDefs *tables = NULL;
        HRESULT result = provider->lpVtbl->get_TableDefs(provider, &tables);
        if (SUCCEEDED(result) && tables)
            database->tables = tables;
        else {
            DAO_RELEASE(tables);
            dao_check(FAILED(result) ? result : E_UNEXPECTED);
        }
    }
}

short __attribute__((thiscall)) MfcDaoRecordsetGetFieldCount(MfcDaoRecordset *recordset) {
    MfcDaoRecordsetInitFields(recordset);
    short count = 0;
    dao_check(recordset->fields->lpVtbl->get_Count(recordset->fields, &count));
    return count;
}

short __attribute__((thiscall)) MfcDaoDatabaseGetTableCount(MfcDaoDatabase *database) {
    MfcDaoDatabaseInitTables(database);
    short count = 0;
    dao_check(database->tables->lpVtbl->get_Count(database->tables, &count));
    return count;
}

#define DAO_BOOLEAN_METHOD(function, type, provider_method, member) \
    BOOL __attribute__((thiscall)) function(const type *object) { \
        __typeof__(object->provider) provider = provider_method(object); \
        VARIANT_BOOL value = VARIANT_FALSE; \
        dao_check(provider->lpVtbl->member(provider, &value)); \
        return value == VARIANT_TRUE; \
    }

DAO_BOOLEAN_METHOD(MfcDaoDatabaseCanUpdate, MfcDaoDatabase, dao_database_provider, get_Updatable)
DAO_BOOLEAN_METHOD(MfcDaoDatabaseCanTransact, MfcDaoDatabase, dao_database_provider, get_Transactions)
DAO_BOOLEAN_METHOD(MfcDaoRecordsetCanUpdate, MfcDaoRecordset, dao_recordset_provider, get_Updatable)
DAO_BOOLEAN_METHOD(MfcDaoRecordsetCanTransact, MfcDaoRecordset, dao_recordset_provider, get_Transactions)
DAO_BOOLEAN_METHOD(MfcDaoRecordsetIsBof, MfcDaoRecordset, dao_recordset_provider, get_BOF)
DAO_BOOLEAN_METHOD(MfcDaoRecordsetIsEof, MfcDaoRecordset, dao_recordset_provider, get_EOF)
#undef DAO_BOOLEAN_METHOD

LONG __attribute__((thiscall)) MfcDaoRecordsetGetRecordCount(MfcDaoRecordset *recordset) {
    DAORecordset *provider = dao_recordset_provider(recordset);
    LONG count = 0;
    dao_check(provider->lpVtbl->get_RecordCount(provider, &count));
    return count;
}

static HRESULT dao_field_item(MfcDaoRecordset *recordset, MfcDaoKey key, DAOField **out) {
    HRESULT result = dao_init_fields(recordset);
    VARIANT argument;
    if (SUCCEEDED(result))
        result = dao_key_variant(key, &argument);
    if (SUCCEEDED(result)) {
        result = recordset->fields->lpVtbl->get_Item(recordset->fields, argument, out);
        VariantClear(&argument);
    }
    return SUCCEEDED(result) && !*out ? E_UNEXPECTED : result;
}

static HRESULT dao_table_item(MfcDaoDatabase *database, MfcDaoKey key, DAOTableDef **out) {
    MfcDaoDatabaseInitTables(database);
    VARIANT argument;
    HRESULT result = dao_key_variant(key, &argument);
    if (SUCCEEDED(result)) {
        result = database->tables->lpVtbl->get_Item(database->tables, argument, out);
        VariantClear(&argument);
    }
    return SUCCEEDED(result) && !*out ? E_UNEXPECTED : result;
}

static void dao_apply_strings(HRESULT result, BSTR *text, MfcString **destinations, unsigned count) {
    if (SUCCEEDED(result)) {
        for (unsigned i = 0; i < count; ++i)
            string_set(destinations[i], text[i], (int)SysStringLen(text[i]), string_wide);
    }
    for (unsigned i = 0; i < count; ++i)
        SysFreeString(text[i]);
}

#define DAO_READ_PROPERTY(object, member, out) do { \
    if (SUCCEEDED(result)) \
        result = (object)->lpVtbl->member((object), (out)); \
} while (0)

static HRESULT dao_read_field_info(DAOField *field, MfcDaoFieldInfo *info, DWORD options) {
    if (!(options & (dao_info_primary | dao_info_secondary | dao_info_all)))
        return S_OK;
    HRESULT result = S_OK;
    MfcDaoFieldInfo values = {0};
    BSTR text[7] = {0};
    MfcString *destinations[] = {
        &info->name, &info->foreign_name, &info->source_field, &info->source_table,
        &info->validation_rule, &info->validation_text, &info->default_value,
    };
    unsigned count = 1;
    VARIANT_BOOL required = VARIANT_FALSE, zero_length = VARIANT_FALSE;
    VARIANT default_value = {.vt = VT_EMPTY}, formatted = {.vt = VT_EMPTY};
    DAO_READ_PROPERTY(field, get_Name, &text[0]);
    DAO_READ_PROPERTY(field, get_Type, &values.type);
    DAO_READ_PROPERTY(field, get_Size, &values.size);
    DAO_READ_PROPERTY(field, get_Attributes, &values.attributes);
    if (options & (dao_info_secondary | dao_info_all)) {
        count = 4;
        DAO_READ_PROPERTY(field, get_OrdinalPosition, &values.ordinal);
        DAO_READ_PROPERTY(field, get_Required, &required);
        DAO_READ_PROPERTY(field, get_AllowZeroLength, &zero_length);
        DAO_READ_PROPERTY(field, get_CollatingOrder, &values.collating_order);
        DAO_READ_PROPERTY(field, get_ForeignName, &text[1]);
        DAO_READ_PROPERTY(field, get_SourceField, &text[2]);
        DAO_READ_PROPERTY(field, get_SourceTable, &text[3]);
    }
    if (options & dao_info_all) {
        count = ARRAYSIZE(text);
        DAO_READ_PROPERTY(field, get_ValidationRule, &text[4]);
        DAO_READ_PROPERTY(field, get_ValidationText, &text[5]);
        DAO_READ_PROPERTY(field, get_DefaultValue, &default_value);
        if (SUCCEEDED(result) && default_value.vt != VT_NULL && default_value.vt != VT_EMPTY) {
            result = VariantChangeType(&formatted, &default_value, 0, VT_BSTR);
            if (SUCCEEDED(result)) {
                text[6] = formatted.bstrVal;
                formatted.vt = VT_EMPTY;
            }
        }
    }
    VariantClear(&formatted);
    VariantClear(&default_value);
    dao_apply_strings(result, text, destinations, count);
    if (SUCCEEDED(result)) {
        info->type = values.type;
        info->size = values.size;
        info->attributes = values.attributes;
        if (options & (dao_info_secondary | dao_info_all)) {
            info->ordinal = values.ordinal;
            info->required = required == VARIANT_TRUE;
            info->allow_zero_length = zero_length == VARIANT_TRUE;
            info->collating_order = values.collating_order;
        }
    }
    return result;
}

void __cdecl MfcDaoGetFieldInfo(DAOField *field, MfcDaoFieldInfo *info, DWORD options) {
    if (!field || !info)
        AfxThrowInvalidArgException();
    dao_check(dao_read_field_info(field, info, options));
}

static HRESULT dao_read_table_info(DAOTableDef *table, MfcDaoTableInfo *info, DWORD options) {
    if (!(options & (dao_info_primary | dao_info_secondary | dao_info_all)))
        return S_OK;
    HRESULT result = S_OK;
    LONG attributes = 0, record_count = 0;
    VARIANT_BOOL updatable = VARIANT_FALSE;
    VARIANT created = {.vt = VT_EMPTY}, updated = {.vt = VT_EMPTY};
    BSTR text[5] = {0};
    MfcString *destinations[] = {&info->name, &info->source_table, &info->connect, &info->validation_rule, &info->validation_text};
    unsigned count = 1;
    DAO_READ_PROPERTY(table, get_Name, &text[0]);
    DAO_READ_PROPERTY(table, get_Updatable, &updatable);
    DAO_READ_PROPERTY(table, get_Attributes, &attributes);
    if (options & (dao_info_secondary | dao_info_all)) {
        count = 3;
        DAO_READ_PROPERTY(table, get_DateCreated, &created);
        DAO_READ_PROPERTY(table, get_LastUpdated, &updated);
        DAO_READ_PROPERTY(table, get_SourceTableName, &text[1]);
        DAO_READ_PROPERTY(table, get_Connect, &text[2]);
    }
    if (options & dao_info_all) {
        count = ARRAYSIZE(text);
        DAO_READ_PROPERTY(table, get_ValidationRule, &text[3]);
        DAO_READ_PROPERTY(table, get_ValidationText, &text[4]);
        DAO_READ_PROPERTY(table, get_RecordCount, &record_count);
    }
    if (SUCCEEDED(result)) {
        info->updatable = updatable == VARIANT_TRUE;
        info->attributes = attributes;
        if (options & (dao_info_secondary | dao_info_all)) {
            info->created = (MfcDaoDate){.value = created.vt == VT_DATE ? created.date : 0, .status = created.vt == VT_DATE ? 0 : 1};
            info->updated = (MfcDaoDate){.value = updated.vt == VT_DATE ? updated.date : 0, .status = updated.vt == VT_DATE ? 0 : 1};
        }
        if (options & dao_info_all)
            info->record_count = record_count;
    }
    VariantClear(&created);
    VariantClear(&updated);
    dao_apply_strings(result, text, destinations, count);
    return result;
}
#undef DAO_READ_PROPERTY

void __attribute__((thiscall)) MfcDaoDatabaseFillTableInfo(MfcDaoDatabase *database, DAOTableDef *table,
                                                          MfcDaoTableInfo *info, DWORD options) {
    (void)database;
    if (!table || !info)
        AfxThrowInvalidArgException();
    dao_check(dao_read_table_info(table, info, options));
}

static void dao_recordset_field_info(MfcDaoRecordset *recordset, MfcDaoKey key, MfcDaoFieldInfo *info, DWORD options) {
    if (!info)
        AfxThrowInvalidArgException();
    DAOField *field = NULL;
    HRESULT result = dao_field_item(recordset, key, &field);
    if (SUCCEEDED(result))
        result = dao_read_field_info(field, info, options);
    DAO_RELEASE(field);
    dao_check(result);
}

static void dao_database_table_info(MfcDaoDatabase *database, MfcDaoKey key, MfcDaoTableInfo *info, DWORD options) {
    if (!info)
        AfxThrowInvalidArgException();
    DAOTableDef *table = NULL;
    HRESULT result = dao_table_item(database, key, &table);
    if (SUCCEEDED(result))
        result = dao_read_table_info(table, info, options);
    DAO_RELEASE(table);
    dao_check(result);
}

void __attribute__((thiscall)) MfcDaoRecordsetGetFieldInfo(MfcDaoRecordset *recordset, int index,
                                                           MfcDaoFieldInfo *info, DWORD options) {
    dao_recordset_field_info(recordset, (MfcDaoKey){.index = index}, info, options);
}

void __attribute__((thiscall)) MfcDaoRecordsetGetFieldInfoByName(MfcDaoRecordset *recordset, LPCWSTR name,
                                                                 MfcDaoFieldInfo *info, DWORD options) {
    if (!name)
        AfxThrowInvalidArgException();
    dao_recordset_field_info(recordset, (MfcDaoKey){.name = name}, info, options);
}

void __attribute__((thiscall)) MfcDaoDatabaseGetTableInfo(MfcDaoDatabase *database, int index,
                                                         MfcDaoTableInfo *info, DWORD options) {
    dao_database_table_info(database, (MfcDaoKey){.index = index}, info, options);
}

void __attribute__((thiscall)) MfcDaoDatabaseGetTableInfoByName(MfcDaoDatabase *database, LPCWSTR name,
                                                               MfcDaoTableInfo *info, DWORD options) {
    if (!name)
        AfxThrowInvalidArgException();
    dao_database_table_info(database, (MfcDaoKey){.name = name}, info, options);
}

void __attribute__((thiscall)) MfcDaoRecordsetMove(MfcDaoRecordset *recordset, LONG count) {
    DAORecordset *provider = dao_recordset_provider(recordset);
    const DAORecordsetVtbl *table = provider->lpVtbl;
    HRESULT result;
    switch (count) {
    case INT32_MIN:
        result = table->MoveFirst(provider);
        break;
    case INT32_MAX:
        result = table->_30_MoveLast(provider);
        break;
    case 1:
        result = table->MoveNext(provider);
        break;
    case -1:
        result = table->MovePrevious(provider);
        break;
    default:
        result = table->Move(provider, count, dao_missing());
        break;
    }
    dao_check(result);
    recordset->deleted = FALSE;
}

#define DAO_MOVE_METHOD(name, count) \
    void __attribute__((thiscall)) MfcDaoRecordsetMove##name(MfcDaoRecordset *recordset) { \
        recordset->vtable->move(recordset, count); \
    }
DAO_MOVE_METHOD(First, INT32_MIN)
DAO_MOVE_METHOD(Last, INT32_MAX)
DAO_MOVE_METHOD(Next, 1)
DAO_MOVE_METHOD(Previous, -1)
#undef DAO_MOVE_METHOD

static MfcString *__attribute__((thiscall)) dao_default_source(MfcDaoRecordset *recordset, MfcString *result) {
    (void)recordset;
    return MfcStringInit(result);
}

static HRESULT dao_use_recordset(MfcDaoRecordset *recordset, DAORecordset *provider, int type, int options) {
    if (!provider)
        return E_UNEXPECTED;
    VARIANT_BOOL updatable = VARIANT_FALSE;
    const HRESULT result = provider->lpVtbl->get_Updatable(provider, &updatable);
    if (FAILED(result)) {
        provider->lpVtbl->Close(provider);
        DAO_RELEASE(provider);
        return result;
    }
    recordset->provider = provider;
    recordset->type = type;
    recordset->options = options;
    recordset->open = TRUE;
    recordset->appendable = updatable == VARIANT_TRUE || (options & dbAppendOnly);
    recordset->scrollable = type != dbOpenForwardOnly && !(options & dbForwardOnly);
    *MfcPointerMapAt(&recordset->database->open_recordsets, recordset) = recordset;
    return S_OK;
}

void __attribute__((thiscall)) MfcDaoRecordsetOpen(MfcDaoRecordset *recordset, int type, LPCWSTR sql, int options) {
    if (recordset->provider)
        AfxThrowDaoException(0, HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED));
    if (type == -1)
        type = recordset->default_type;
    if (type != dbOpenTable && type != dbOpenDynaset && type != dbOpenSnapshot && type != dbOpenForwardOnly &&
        type != dbOpenDynamic)
        AfxThrowInvalidArgException();

    if (!recordset->database) {
        MfcString path;
        const __typeof__(recordset->vtable->default_database) get_path = recordset->vtable->default_database;
        (get_path ? get_path : dao_default_source)(recordset, &path);
        if (!MfcStringGetLength(&path)) {
            MfcStringDestroy(&path);
            AfxThrowDaoException(0, E_INVALIDARG);
        }
        MfcDaoDatabase *database = MfcDaoDatabaseInit(mfc_allocate(sizeof(*database)), NULL);
        const HRESULT result = dao_database_open(database, path.characters, FALSE, FALSE, NULL, 0, FALSE);
        MfcStringDestroy(&path);
        if (FAILED(result)) {
            MfcDaoDatabaseDestroy(database);
            free(database);
            dao_check(result);
        }
        recordset->database = database;
        recordset->status |= dao_owned_database;
    }

    DAODatabase *database = dao_database_provider(recordset->database);
    if (sql) {
        MfcStringAssignPointerW(&recordset->sql, sql);
    } else {
        MfcString query;
        const __typeof__(recordset->vtable->default_sql) get_sql = recordset->vtable->default_sql;
        (get_sql ? get_sql : dao_default_source)(recordset, &query);
        MfcStringAssignW(&recordset->sql, &query);
        MfcStringDestroy(&query);
    }
    if (!MfcStringGetLength(&recordset->sql))
        AfxThrowDaoException(0, E_INVALIDARG);

    BSTR name = SysAllocStringLen(recordset->sql.characters, (UINT)MfcStringGetLength(&recordset->sql));
    if (!name)
        AfxThrowMemoryException();
    DAORecordset *provider = NULL;
    HRESULT result = database->lpVtbl->OpenRecordset(database, name, dao_number(type), dao_number(options),
                                                     dao_missing(), &provider);
    SysFreeString(name);
    if (FAILED(result))
        DAO_RELEASE(provider);
    else
        result = dao_use_recordset(recordset, provider, type, options);
    dao_check(result);
}

static void dao_read_value(MfcDaoRecordset *recordset, MfcDaoKey key, VARIANT *value) {
    if (!value)
        AfxThrowInvalidArgException();
    DAOField *field = NULL;
    VARIANT result_value = {.vt = VT_EMPTY};
    HRESULT result = dao_field_item(recordset, key, &field);
    if (SUCCEEDED(result))
        result = field->lpVtbl->get_Value(field, &result_value);
    DAO_RELEASE(field);
    if (SUCCEEDED(result))
        result = VariantClear(value);
    if (SUCCEEDED(result))
        *value = result_value;
    else
        VariantClear(&result_value);
    dao_check(result);
}

static void dao_write_value(MfcDaoRecordset *recordset, MfcDaoKey key, const VARIANT *value) {
    if (!value)
        AfxThrowInvalidArgException();
    DAOField *field = NULL;
    HRESULT result = dao_field_item(recordset, key, &field);
    if (SUCCEEDED(result))
        result = field->lpVtbl->put_Value(field, *value);
    DAO_RELEASE(field);
    dao_check(result);
}

void __attribute__((thiscall)) MfcDaoRecordsetReadValueAt(MfcDaoRecordset *recordset, int index, VARIANT *value) {
    dao_read_value(recordset, (MfcDaoKey){.index = index}, value);
}

void __attribute__((thiscall)) MfcDaoRecordsetReadValueNamed(MfcDaoRecordset *recordset, LPCWSTR name, VARIANT *value) {
    if (!name)
        AfxThrowInvalidArgException();
    dao_read_value(recordset, (MfcDaoKey){.name = name}, value);
}

VARIANT *__attribute__((thiscall)) MfcDaoRecordsetGetValueAt(MfcDaoRecordset *recordset, VARIANT *value, int index) {
    VariantInit(value);
    recordset->vtable->read_value_at(recordset, index, value);
    return value;
}

VARIANT *__attribute__((thiscall)) MfcDaoRecordsetGetValueNamed(MfcDaoRecordset *recordset, VARIANT *value, LPCWSTR name) {
    VariantInit(value);
    recordset->vtable->read_value_named(recordset, name, value);
    return value;
}

void __attribute__((thiscall)) MfcDaoRecordsetWriteValueAt(MfcDaoRecordset *recordset, int index, const VARIANT *value) {
    dao_write_value(recordset, (MfcDaoKey){.index = index}, value);
}

void __attribute__((thiscall)) MfcDaoRecordsetWriteValueNamed(MfcDaoRecordset *recordset, LPCWSTR name, const VARIANT *value) {
    if (!name)
        AfxThrowInvalidArgException();
    dao_write_value(recordset, (MfcDaoKey){.name = name}, value);
}

static const MfcDaoRecordsetVtable dao_recordset_vtable = {
    .runtime_class = dao_recordset_class, .destroy = dao_recordset_delete,
    .open_sql = MfcDaoRecordsetOpen, .close = MfcDaoRecordsetClose, .move = MfcDaoRecordsetMove,
    .read_value_at = MfcDaoRecordsetReadValueAt, .read_value_named = MfcDaoRecordsetReadValueNamed,
    .get_value_at = MfcDaoRecordsetGetValueAt, .get_value_named = MfcDaoRecordsetGetValueNamed,
    .write_value_at = MfcDaoRecordsetWriteValueAt, .write_value_named = MfcDaoRecordsetWriteValueNamed,
    .default_database = dao_default_source, .default_sql = dao_default_source,
};
