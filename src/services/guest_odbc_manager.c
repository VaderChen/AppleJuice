/* ODBC 管理員的控制代碼、列舉游標和診斷保存在客體，可直接由常駐 AOT 執行。 */
#define _WIN32_WINNT 0x0601
#define ODBCVER 0x0380
#include <windows.h>
#include <commdlg.h>
#include <sql.h>
#include <sqlext.h>
#include <stdint.h>
#include "guest_odbc_common.h"

typedef struct {WCHAR *name,*value;DWORD value_length;} CatalogRow;
typedef struct {CatalogRow *rows;SIZE_T count,capacity,position;SQLUSMALLINT scope;BOOL active;} Catalog;
typedef struct {const WCHAR *state,*legacy,*message;} DmError;
static const DmError truncated={L"01004",L"01004",L"[AppleJuice][ODBC Driver Manager] String data, right truncated"};
static const DmError bad_direction={L"HY103",L"S1103",L"[AppleJuice][ODBC Driver Manager] Invalid retrieval code"};
static const DmError bad_length={L"HY090",L"S1090",L"[AppleJuice][ODBC Driver Manager] Invalid string or buffer length"};
static const DmError no_memory={L"HY001",L"S1001",L"[AppleJuice][ODBC Driver Manager] Memory allocation error"};
static const DmError system_error={L"HY000",L"S1000",L"[AppleJuice][ODBC Driver Manager] Error reading ODBC configuration"};
static const DmError sequence={L"HY010",L"S1010",L"[AppleJuice][ODBC Driver Manager] Function sequence error"};
typedef struct {WCHAR state[6];WCHAR *message;SQLINTEGER native,column;SQLLEN row;} DriverRecord;
typedef struct {DriverRecord *rows;SQLSMALLINT count;} DriverDiagnostics;
static BOOL copy_diagnostics(DriverDiagnostics *,const DriverDiagnostics *);
typedef struct {void *data;SQLINTEGER length;BOOL owned;} DriverText;
typedef enum {connect_idle,connect_dsn_method,connect_driver_method,connect_browse_method,disconnect_method,set_attribute_method} ConnectMethod;
typedef enum {no_fetch,fetch_regular,fetch_extended,after_bulk} FetchMode;
/* STMT 進入驅動期間持有 DBC。非同步呼叫與資料執行階段會跨越多次入口。 */
typedef enum {
    stmt_idle,stmt_query,stmt_prepare,stmt_execute,stmt_fetch,stmt_scroll,stmt_bind,
    stmt_data,stmt_more,stmt_params,stmt_columns,stmt_describe,stmt_row_count,
    stmt_param_data,stmt_put_data,stmt_close,stmt_release,
    stmt_tables,stmt_column_names,stmt_column_privileges,stmt_table_privileges,stmt_procedure_columns,
    stmt_procedures,stmt_primary_keys,stmt_foreign_keys,stmt_statistics,stmt_special_columns,stmt_type_info,
    stmt_describe_col,stmt_col_attr,stmt_old_col_attr,stmt_get_cursor_name,stmt_set_cursor_name,
    stmt_get_attr,stmt_set_attr,stmt_param_progress,stmt_extended_fetch,stmt_set_pos,stmt_bulk,stmt_scroll_options
} StatementOp;
typedef struct DriverBinding {
    HMODULE library;
    SQLHENV env;
    SQLHENV scope;
    SQLUINTEGER version,pool_mode,pool_match;
    SRWLOCK rating_lock;
    struct PoolGroup *groups;
    unsigned users;
    BOOL modern,unicode;
    struct DriverBinding *next;
} DriverBinding;
struct DmTransaction;
struct WideParameter;
static void release_transaction(struct DmTransaction *);
typedef struct DmHandle {
    SQLHANDLE id;
    SQLSMALLINT type;
    SQLUINTEGER version,pool_mode,pool_match;
    struct DmHandle *next,*parent;
    struct DmHandle *descriptor_owner,*statement_desc[4];
    SQLINTEGER descriptor_attr;
    BOOL bookmark_record;
    SQLULEN legacy_row_count,legacy_param_count,legacy_paramset;
    SQLULEN *rows_fetched,*params_processed;
    SQLUSMALLINT *row_status;
    FetchMode fetch_mode;
    BOOL executed,prepared,has_fetched_rows,legacy_single_fetch,row_status_changed;
    BOOL client_cursors;
    SQLUSMALLINT cursor_commit,cursor_rollback;
    struct ClientCursor *cursor;
    SQLPOINTER fetch_bookmark;
    unsigned children,active_calls;
    BOOL busy,connected,canceling;
    SQLRETURN need_data;
    StatementOp active_op,async_op,data_op;
    struct WideParameter *wide_params,*stream_param;
    DriverText put_text;
    WCHAR pending_surrogate;
    BOOL put_pending;
    DriverText *pending_text;
    unsigned pending_count;
    void *output_text;
    SQLSMALLINT output_length;
    DriverBinding *binding;
    struct PoolEntry *pool_entry;
    BOOL used_statements;
    ConnectMethod connecting;
    BOOL browse_open,connect_wide;
    struct ConnectionSetting *settings,*pending_setting;
    BOOL attribute_warning,attribute_failed;
    DriverDiagnostics attribute_diagnostics;
    struct ConnectionStringCall *string_call;
    WCHAR data_source[SQL_MAX_DSN_LENGTH+1];
    struct DmTransaction *transaction;
    SQLHANDLE raw;
    SQLRETURN last_return;
    const DmError *diagnostic;
    SQLINTEGER native;
    SQLSMALLINT consumed;
    DriverDiagnostics driver_diagnostics;
    Catalog sources,drivers;
} DmHandle;
static DmHandle *handles;
static DriverBinding *bindings;
static SQLUINTEGER process_pool_mode=SQL_CP_OFF;
static void purge_idle_connections(void);
static void release_string_call(struct ConnectionStringCall *);
static void clear_connection_settings(DmHandle *);
static void clear_connection_trace(void);
static void choose_client_cursor(DmHandle *);
static void dispose_cursor(DmHandle *);
static void reset_cursor_rows(DmHandle *);
static void unbind_cursor(DmHandle *);
static BOOL cursor_unbind_live(DmHandle *);
static BOOL cursor_closed_underlying(DmHandle *);
static SQLRETURN cursor_bind(DmHandle *,SQLUSMALLINT,SQLSMALLINT,void *,SQLLEN,SQLLEN *);
static SQLRETURN cursor_data(DmHandle *,SQLUSMALLINT,SQLSMALLINT,void *,SQLLEN,SQLLEN *);
static SQLRETURN cursor_fetch(DmHandle *,SQLSMALLINT,SQLLEN,SQLULEN *,SQLUSMALLINT *,BOOL);
static BOOL cursor_attribute(DmHandle *,BOOL,SQLINTEGER,void *,SQLINTEGER *,SQLRETURN *);
static SQLRETURN cursor_position(DmHandle *,SQLSETPOSIROW,SQLUSMALLINT,SQLUSMALLINT);
static SQLRETURN cursor_scroll_options(DmHandle *,SQLUSMALLINT,SQLLEN,SQLUSMALLINT);
static BOOL cursor_row_count(DmHandle *,SQLLEN *,SQLRETURN *);
static void close_cursor_reader(DmHandle *);
static const DmError *remember_cursor_query(DmHandle *,BOOL,const DriverText *);
static void finish_cursor_query(DmHandle *,StatementOp,SQLRETURN);
static BOOL cursor_info(SQLUSMALLINT,SQLUINTEGER *);
static void complete_cursor_transaction(DmHandle *,SQLSMALLINT);
typedef enum {replay_before_connect,replay_after_connect,replay_pooled} ReplayPhase;
static void replay_connection_settings(DmHandle *,ReplayPhase);
static BOOL hash_connection_settings(DmHandle *,HCRYPTHASH);
static BOOL may_pool_connection(DmHandle *);
static SQLRETURN set_token_attributes(DmHandle *,SQLHANDLE,DriverDiagnostics *);
static const DmError setting_failed={L"IM006",L"IM006",L"[AppleJuice][ODBC Driver Manager] Driver could not set a connection attribute"};
static void clear_parameters(DmHandle *);
static DmHandle *parameter_owner(DmHandle *s){
    DmHandle *d=s->statement_desc[SQL_ATTR_APP_PARAM_DESC-SQL_ATTR_APP_ROW_DESC];
    return d && !d->descriptor_owner?d:s;
}
static DmHandle *descriptor_parameters(DmHandle *d){
    if(!d->descriptor_owner)return d;
    return d->descriptor_attr==SQL_ATTR_APP_PARAM_DESC?d->descriptor_owner:NULL;
}
static BOOL parameter_descriptor_field(DmHandle *,SQLSMALLINT,SQLSMALLINT,void *,SQLINTEGER *);
static void parameter_descriptor_write(DmHandle *,SQLSMALLINT,SQLSMALLINT,void *);
static SQLRETURN restore_parameter_record(DmHandle *,SQLSMALLINT);
static void update_parameter_record(DmHandle *,SQLSMALLINT,SQLLEN,void *,SQLLEN *,SQLLEN *);
static void forget_parameter_record(DmHandle *,SQLSMALLINT);
static BOOL copy_parameter_records(DmHandle *,BOOL,struct WideParameter **);
static void free_parameter_records(struct WideParameter *);
static uintptr_t next_id=1;
static SRWLOCK handles_lock=SRWLOCK_INIT;
static void clear_driver_diagnostics(DriverDiagnostics *records){
    for(int i=0;i<records->count;++i)release(records->rows[i].message);
    release(records->rows);*records=(DriverDiagnostics){0};
}
static void clear_catalog(Catalog *catalog){
    for(SIZE_T i=0;i<catalog->count;++i){release(catalog->rows[i].name);release(catalog->rows[i].value);}
    release(catalog->rows);*catalog=(Catalog){0};
}
static void free_text(DriverText *s){if(s->owned)release(s->data);}
static void clear_statement_text(DmHandle *h){
    for(unsigned i=0;i<h->pending_count;++i)free_text(&h->pending_text[i]);
    release(h->pending_text);h->pending_text=NULL;h->pending_count=0;
    release(h->output_text);h->output_text=NULL;
}
static void dispose(DmHandle *h){
    clear_catalog(&h->sources);clear_catalog(&h->drivers);clear_driver_diagnostics(&h->driver_diagnostics);
    clear_driver_diagnostics(&h->attribute_diagnostics);
    clear_statement_text(h);clear_parameters(h);release_string_call(h->string_call);release_transaction(h->transaction);
    clear_connection_settings(h);dispose_cursor(h);release(h);
}
BOOL WINAPI DriverManagerEntry(HINSTANCE module,DWORD reason,void *reserved){
    (void)module;
    if(reason==DLL_PROCESS_DETACH && !reserved){
        while(handles){DmHandle *h=handles;handles=h->next;dispose(h);}
        clear_connection_trace();
    }
    return TRUE;
}
static DmHandle *find_handle(SQLSMALLINT type,SQLHANDLE id){
    for(DmHandle *h=handles;h;h=h->next)if(h->id==id && h->type==type)return h;
    return NULL;
}
static SQLRETURN recorded(DmHandle *h,SQLRETURN result,const DmError *error,LSTATUS native){
    clear_driver_diagnostics(&h->driver_diagnostics);
    h->last_return=result;h->diagnostic=error;h->native=native;h->consumed=0;return result;
}
static DmHandle *new_handle(SQLSMALLINT type,DmHandle *parent){
    if(!next_id)return NULL;
    DmHandle *h=allocate(sizeof(*h));if(!h)return NULL;
    h->id=(SQLHANDLE)next_id++;h->type=type;h->parent=parent;
    if(parent){++parent->children;h->version=parent->version;}
    h->next=handles;handles=h;return h;
}
static void unlink_handle(DmHandle *h){
    DmHandle **link=&handles;
    while(*link!=h)link=&(*link)->next;
    *link=h->next;
    if(h->parent)--h->parent->children;
}
static SQLRETURN alloc_environment(SQLUINTEGER version,SQLHENV *out){
    if(!out)return SQL_ERROR;
    AcquireSRWLockExclusive(&handles_lock);
    DmHandle *h=new_handle(SQL_HANDLE_ENV,NULL);
    if(h){h->version=version;h->pool_mode=process_pool_mode;h->pool_match=SQL_CP_STRICT_MATCH;}
    *out=h?h->id:SQL_NULL_HENV;
    ReleaseSRWLockExclusive(&handles_lock);return h?SQL_SUCCESS:SQL_ERROR;
}
SQLRETURN SQL_API aj_SQLAllocEnv(SQLHENV *out){return alloc_environment(SQL_OV_ODBC2,out);}
SQLRETURN SQL_API aj_SQLFreeEnv(SQLHENV id){
    AcquireSRWLockExclusive(&handles_lock);
    DmHandle *h=find_handle(SQL_HANDLE_ENV,id);
    if(h && (h->children || h->busy)){
        recorded(h,SQL_ERROR,&sequence,0);ReleaseSRWLockExclusive(&handles_lock);return SQL_ERROR;
    }
    if(h)unlink_handle(h);
    ReleaseSRWLockExclusive(&handles_lock);
    if(!h)return SQL_INVALID_HANDLE;
    dispose(h);purge_idle_connections();return SQL_SUCCESS;
}
#include "guest_odbc_manager_diagnostics.inc"
#include "guest_odbc_manager_catalog.inc"
#include "guest_odbc_driver_connect.inc"
#include "guest_odbc_driver_statement.inc"
#include "guest_odbc_driver_catalog_functions.inc"
#include "guest_odbc_result_description.inc"
#include "guest_odbc_transactions.inc"
#include "guest_odbc_connection_queries.inc"
#include "guest_odbc_standard_handles.inc"
#include "guest_odbc_environment.inc"
#include "guest_odbc_source_info.inc"
#include "guest_odbc_connection_strings.inc"
#include "guest_odbc_descriptors.inc"
#include "guest_odbc_statement_attributes.inc"
#include "guest_odbc_positioned_rows.inc"
#include "guest_odbc_parameters.inc"
#include "guest_odbc_connection_attributes.inc"
#include "guest_odbc_cursor.inc"
