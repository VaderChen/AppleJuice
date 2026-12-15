/* ODBC 安裝程式的狀態與輸出字串保存在客體內，檔案與字碼頁經虛擬 Windows 服務存取。 */
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <odbcinst.h>
#include <sqlext.h>
#include <stdint.h>

static DWORD error_slot=FLS_OUT_OF_INDEXES;
static volatile LONG config_mode;
typedef struct { DWORD code; WCHAR *message; } ErrorRecord;
typedef struct { unsigned count; BOOL in_setup; UWORD setup_mode; ErrorRecord records[8]; } ErrorQueue;

#include "guest_odbc_common.h"
static void clear(ErrorQueue *queue){
    if(queue)while(queue->count)release(queue->records[--queue->count].message);
}
static void WINAPI dispose_queue(void *p){clear(p);release(p);}
BOOL WINAPI InstallerModuleEntry(HINSTANCE module,DWORD reason,void *reserved){
    (void)module;
    if(reason==DLL_PROCESS_ATTACH){error_slot=FlsAlloc(dispose_queue);return error_slot!=FLS_OUT_OF_INDEXES;}
    if(reason==DLL_PROCESS_DETACH && !reserved && error_slot!=FLS_OUT_OF_INDEXES)FlsFree(error_slot);
    return TRUE;
}
static void begin_call(void){clear(FlsGetValue(error_slot));}
static ErrorQueue *thread_queue(void){
    ErrorQueue *queue=FlsGetValue(error_slot);
    if(!queue){
        queue=allocate(sizeof(*queue));
        if(!queue || !FlsSetValue(error_slot,queue)){release(queue);return NULL;}
    }
    return queue;
}
/* 一般呼叫共享組態。驅動回呼使用呼叫執行緒自己的模式，巢狀及同時配置皆可區分。 */
static UWORD effective_mode(void){
    ErrorQueue *queue=FlsGetValue(error_slot);
    return queue && queue->in_setup?queue->setup_mode:(UWORD)InterlockedCompareExchange(&config_mode,0,0);
}
static void reset_setup_mode(void){
    ErrorQueue *queue=FlsGetValue(error_slot);
    if(!queue || !queue->in_setup)InterlockedExchange(&config_mode,ODBC_BOTH_DSN);
}
static const WCHAR *const messages[]={
    NULL,L"General installer error",L"Invalid buffer length",L"Invalid window handle",L"Invalid string",
    L"Invalid request type",L"Component not found",L"Invalid name",L"Invalid keyword-value pair",
    L"Invalid data source name",L"Invalid setup information file",L"Request failed",L"Invalid path",
    L"Unable to load library",L"Invalid parameter sequence",L"Invalid log file",L"User canceled",
    L"Usage count update failed",L"Unable to create data source",L"Unable to write system information",
    L"Unable to remove data source",L"Out of memory",L"Output string truncated"
};
static SQLRETURN post(DWORD code,const WCHAR *message){
    if(!code || code>=sizeof(messages)/sizeof(*messages))return SQL_ERROR;
    ErrorQueue *queue=thread_queue();
    if(!queue)return SQL_ERROR;
    if(queue->count==sizeof(queue->records)/sizeof(*queue->records))return SQL_ERROR;
    WCHAR *copy=message?duplicate(message):NULL;
    if(message && !copy)return SQL_ERROR;
    queue->records[queue->count++]=(ErrorRecord){code,copy};
    return SQL_SUCCESS;
}
static BOOL failure(DWORD code){post(code,NULL);return FALSE;}
typedef struct {WCHAR *text[4];} WideArgs;
static void free_args(WideArgs *args){for(unsigned i=0;i<4;++i)release(args->text[i]);}
static BOOL convert_args(WideArgs *args,const char *a,const char *b,const char *c,const char *d){
    const char *input[]={a,b,c,d};
    for(unsigned i=0;i<4;++i){
        args->text[i]=NULL;
        if(!input[i])continue;
        const int n=MultiByteToWideChar(CP_ACP,0,input[i],-1,NULL,0);
        if(n>0)args->text[i]=allocate((SIZE_T)n*sizeof(WCHAR));
        if(!args->text[i] || !MultiByteToWideChar(CP_ACP,0,input[i],-1,args->text[i],n)){
            for(unsigned j=0;j<=i;++j)release(args->text[j]);
            return FALSE;
        }
    }
    return TRUE;
}
static SQLRETURN installer_error(BOOL wide,WORD index,DWORD *code,void *output,WORD capacity,WORD *length){
    if(!index)return SQL_ERROR;
    ErrorQueue *queue=FlsGetValue(error_slot);
    if(!queue || index>queue->count){
        if(length)*length=0;
        if(output && capacity)copy_text(wide,output,capacity,L"");
        return SQL_NO_DATA;
    }
    const ErrorRecord *r=&queue->records[index-1];
    const DWORD n=copy_text(wide,output,capacity,r->message?r->message:messages[r->code]);
    if(code)*code=r->code;
    if(length)*length=(WORD)(n>UINT16_MAX?UINT16_MAX:n);
    return !output || n>=capacity?SQL_SUCCESS_WITH_INFO:SQL_SUCCESS;
}
SQLRETURN WINAPI aj_SQLInstallerError(WORD i,DWORD *code,LPSTR out,WORD cap,WORD *n){return installer_error(FALSE,i,code,out,cap,n);}
SQLRETURN WINAPI aj_SQLInstallerErrorW(WORD i,DWORD *code,LPWSTR out,WORD cap,WORD *n){return installer_error(TRUE,i,code,out,cap,n);}
SQLRETURN WINAPI aj_SQLPostInstallerErrorW(DWORD code,LPCWSTR text){return post(code,text);}
SQLRETURN WINAPI aj_SQLPostInstallerError(DWORD code,LPCSTR text){
    WideArgs a;if(!convert_args(&a,text,NULL,NULL,NULL))return SQL_ERROR;
    SQLRETURN result=post(code,a.text[0]);free_args(&a);return result;
}
BOOL WINAPI aj_SQLSetConfigMode(UWORD mode){
    begin_call();
    if(mode>ODBC_SYSTEM_DSN)return failure(ODBC_ERROR_INVALID_PARAM_SEQUENCE);
    ErrorQueue *queue=FlsGetValue(error_slot);
    if(queue && queue->in_setup)queue->setup_mode=mode;else InterlockedExchange(&config_mode,mode);
    return TRUE;
}
BOOL WINAPI aj_SQLGetConfigMode(UWORD *mode){
    begin_call();
    if(mode)*mode=effective_mode();
    return TRUE;
}
static BOOL valid_dsn(const WCHAR *name){
    static const WCHAR forbidden[]=L"[]{}(),;?*=!@\\";
    if(!name || !*name)return FALSE;
    for(unsigned i=0;name[i];++i){
        if(i>=SQL_MAX_DSN_LENGTH)return FALSE;
        for(unsigned j=0;forbidden[j];++j)if(name[i]==forbidden[j])return FALSE;
    }
    return TRUE;
}
BOOL WINAPI aj_SQLValidDSNW(LPCWSTR name){begin_call();return valid_dsn(name);}
BOOL WINAPI aj_SQLValidDSN(LPCSTR name){
    begin_call();WideArgs a;if(!convert_args(&a,name,NULL,NULL,NULL))return failure(ODBC_ERROR_OUT_OF_MEM);
    BOOL result=valid_dsn(a.text[0]);free_args(&a);return result;
}
#include "guest_odbc_file_dsn.inc"
#include "guest_odbc_registry.inc"
#include "guest_odbc_data_sources.inc"
#include "guest_odbc_setup.inc"
#include "guest_odbc_components.inc"
#include "guest_odbc_driver_removal.inc"
#include "guest_odbc_dialogs.inc"

/* 讓本機 SDK 驗證所有參數、指標寬度與 x86 stdcall；不連結其實作。 */
#define INSTALLER_API(name,bytes,ordinal) _Static_assert(__builtin_types_compatible_p(__typeof__(&aj_##name),__typeof__(&name)),#name);
#include "odbc_installer_exports.inc"
#include "odbc_registry_exports.inc"
#include "odbc_data_source_exports.inc"
#include "odbc_setup_exports.inc"
#include "odbc_component_exports.inc"
#undef INSTALLER_API
