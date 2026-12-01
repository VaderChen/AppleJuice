/* WINRTEXCEPTIONINFO 的前八個欄位由 VC 執行階段讀取，後方接 PrepareThrow。 */
typedef struct CxErrorInfo CxErrorInfo;
typedef struct {
    BSTR description,restricted,reference,sid;
    HRESULT hr;
    IUnknown *details;
    const void *type;
    UINT size;
} CxErrorFields;
struct CxErrorInfo {
    CxErrorFields fields;
    void (WINAPI *prepare)(CxErrorInfo **);
};
typedef struct {
    void **views[4];
    CxErrorInfo error;
    CxControl *control;
    IUnknown *marshal;
} CxException;
_Static_assert(sizeof(CxErrorFields)==8*sizeof(void *),"WinRT exception information");

__declspec(dllimport) HRESULT WINAPI GetRestrictedErrorInfo(IUnknown **);
__declspec(dllimport) HRESULT WINAPI SetRestrictedErrorInfo(IUnknown *);
__declspec(dllimport) BOOL WINAPI RoOriginateError(HRESULT,HSTRING);
__declspec(dllimport) BOOL WINAPI RoOriginateLanguageException(HRESULT,HSTRING,IUnknown *);
__declspec(dllimport) BOOL WINAPI RoTransformError(HRESULT,HRESULT,HSTRING);
__declspec(dllimport) void *__cdecl __GetPlatformExceptionInfo(int *);
__declspec(dllimport) __attribute__((noreturn)) void WINAPI _CxxThrowException(void *,const void *);
typedef HRESULT (WINAPI *CxErrorDetails)(IUnknown *,BSTR *,HRESULT *,BSTR *,BSTR *);
typedef HRESULT (WINAPI *CxErrorReference)(IUnknown *,BSTR *);

#define CX_CLASS(name) extern const unsigned char cx_throw_##name[]; extern void **const cx_views_##name[4];
CX_CLASS(Exception)
CX_CLASS(COMException)
#define CX_EXCEPTION(name,hr) CX_CLASS(name)
#include "vccorlib_exception_types.inc"
#undef CX_EXCEPTION
#undef CX_CLASS

typedef struct {
    HRESULT hr;
    const void *type;
    void **const *views;
    const WCHAR *name;
    UINT32 length;
} CxExceptionClass;
#define CX_WIDE_(x) L##x
#define CX_WIDE(x) CX_WIDE_(x)
#define CX_CLASS(name,hr) {(HRESULT)(hr),cx_throw_##name,cx_views_##name,L"Platform." CX_WIDE(#name),sizeof("Platform.")+sizeof(#name)-2}
static const CxExceptionClass cx_classes[]={
    CX_CLASS(Exception,0),CX_CLASS(COMException,0),
#define CX_EXCEPTION(name,hr) CX_CLASS(name,hr),
#include "vccorlib_exception_types.inc"
#undef CX_EXCEPTION
};
#undef CX_CLASS

static const CxExceptionClass *cx_class_for(HRESULT hr){
    for(unsigned i=2;i<sizeof(cx_classes)/sizeof(cx_classes[0]);++i)if(cx_classes[i].hr==hr)return &cx_classes[i];
    return &cx_classes[1];
}

static const CxExceptionClass *cx_identify(const CxException *object){
    for(unsigned i=0;i<sizeof(cx_classes)/sizeof(cx_classes[0]);++i)
        if(object->views[0]==cx_classes[i].views[0])return &cx_classes[i];
    return NULL;
}

/* VC14 的解碼名稱由 CRT 名稱清單管理。RTTI 表中的靜態 type_info 本身沒有逐項釋放工作。 */
void *__thiscall cx_rtti_dispose(void *self,unsigned flags){
    void *allocation=(flags&2)?(size_t *)self-1:self;
    if(flags&1)free(allocation);
    return allocation;
}

static void cx_clear_error(CxErrorFields *fields){
    SysFreeString(fields->description);fields->description=NULL;
    SysFreeString(fields->restricted);fields->restricted=NULL;
    SysFreeString(fields->reference);fields->reference=NULL;
    SysFreeString(fields->sid);fields->sid=NULL;
    IUnknown *details=fields->details;fields->details=NULL;
    if(details)IUnknown_Release(details);
}

static int cx_take_error(CxErrorFields *fields){
    IUnknown *details=NULL;
    if(GetRestrictedErrorInfo(&details)!=S_OK || !details)return 0;
    BSTR description=NULL,restricted=NULL,reference=NULL,sid=NULL;
    HRESULT hr=fields->hr;
    void **table=*(void ***)details;
    HRESULT result=((CxErrorDetails)table[3])(details,&description,&hr,&restricted,&sid);
    if(SUCCEEDED(result) && !restricted)((CxErrorReference)table[4])(details,&reference);
    if(FAILED(result)){
        SysFreeString(description);SysFreeString(restricted);SysFreeString(reference);SysFreeString(sid);
        IUnknown_Release(details);
        return 0;
    }
    cx_clear_error(fields);
    fields->description=description;fields->restricted=restricted;
    fields->reference=reference;fields->sid=sid;fields->hr=hr;fields->details=details;
    return 1;
}

static void WINAPI cx_prepare_throw(CxErrorInfo **slot){
    CxErrorFields *fields=&(*slot)->fields;
    if(fields->details && fields->hr!=E_OUTOFMEMORY)return;
    HSTRING message=NULL;
    if(fields->restricted)WindowsCreateString(fields->restricted,SysStringLen(fields->restricted),&message);
    SetRestrictedErrorInfo(NULL);
    RoOriginateLanguageException(fields->hr,message,NULL);
    WindowsDeleteString(message);
    cx_take_error(fields);
}

static CxException *cx_initialize_exception(CxException *object,const CxExceptionClass *kind,HRESULT hr,BSTR message){
    for(unsigned i=0;i<4;++i)object->views[i]=kind->views[i];
    object->error=(CxErrorInfo){.fields={.restricted=message,.hr=hr,.type=kind->type,.size=sizeof(CxErrorFields)},
                               .prepare=cx_prepare_throw};
    ((CxErrorInfo **)object)[-1]=&object->error;
    object->marshal=(IUnknown *)(uintptr_t)-1;
    return object;
}

static CxException *cx_construct(CxException *object,const CxExceptionClass *kind,HRESULT hr,HSTRING message,int explicit_message){
    if(SUCCEEDED(hr))cx_raise(E_INVALIDARG);
    BSTR text=NULL;
    if(explicit_message){
        BOOL embedded=FALSE;
        cx_check(WindowsStringHasEmbeddedNull(message,&embedded));
        if(embedded)cx_raise(E_INVALIDARG);
        UINT32 length=0;
        const WCHAR *data=WindowsGetStringRawBuffer(message,&length);
        text=SysAllocStringLen(data,length);
        if(!text)cx_raise(E_OUTOFMEMORY);
    }
    return cx_initialize_exception(object,kind,hr,text);
}

static CxException *cx_new_exception(HRESULT hr,HSTRING message,int explicit_message){
    if(SUCCEEDED(hr))cx_raise(E_INVALIDARG);
    BSTR text=NULL;
    if(explicit_message){
        BOOL embedded=FALSE;
        cx_check(WindowsStringHasEmbeddedNull(message,&embedded));
        if(embedded)cx_raise(E_INVALIDARG);
    }
    CxException *object=cx_allocate_object(offsetof(CxException,control),sizeof(CxException),0,1);
    if(explicit_message){
        UINT32 length;
        const WCHAR *data=WindowsGetStringRawBuffer(message,&length);
        text=SysAllocStringLen(data,length);
        if(!text){
            cx_storage_free(object->control);cx_storage_free(object);
            cx_raise(E_OUTOFMEMORY);
        }
    }
    return cx_initialize_exception(object,cx_class_for(hr),hr,text);
}

CxException *cx_create_exception(HRESULT hr){return cx_new_exception(hr,NULL,0);}
CxException *cx_create_exception_message(HRESULT hr,HSTRING msg){return cx_new_exception(hr,msg,1);}
CxException *cx_ctor_Exception(CxException *self,HRESULT hr){return cx_construct(self,&cx_classes[0],hr,NULL,0);}
CxException *cx_ctor_msg_Exception(CxException *self,HRESULT hr,HSTRING msg){return cx_construct(self,&cx_classes[0],hr,msg,1);}
CxException *cx_ctor_COMException(CxException *self,HRESULT hr){return cx_construct(self,&cx_classes[1],hr,NULL,0);}
CxException *cx_ctor_msg_COMException(CxException *self,HRESULT hr,HSTRING msg){return cx_construct(self,&cx_classes[1],hr,msg,1);}
#define CX_EXCEPTION(name,value) \
    CxException *cx_ctor_##name(CxException *self){return cx_construct(self,cx_class_for((HRESULT)value),(HRESULT)value,NULL,0);} \
    CxException *cx_ctor_msg_##name(CxException *self,HSTRING msg){return cx_construct(self,cx_class_for((HRESULT)value),(HRESULT)value,msg,1);} \
    void WINAPI cx_raise_##name(void){cx_raise((HRESULT)value);}
#include "vccorlib_exception_types.inc"
#undef CX_EXCEPTION

static INIT_ONCE cx_oom_once=INIT_ONCE_STATIC_INIT;
static struct { CxErrorInfo *info; CxException object; } cx_oom_storage;
static CxControl cx_oom_control;
static void WINAPI cx_prepare_oom(CxErrorInfo **slot){
    (void)slot;
    /* 緊急共用實例只保留不變資料；每條執行緒有自己的 restricted error channel。 */
    RoOriginateLanguageException(E_OUTOFMEMORY,NULL,NULL);
}
static BOOL WINAPI cx_init_oom(INIT_ONCE *once,void *argument,void **result){
    (void)once;(void)argument;(void)result;
    CxException *object=&cx_oom_storage.object;
    cx_control_init(&cx_oom_control,(IUnknown *)object,0,0,1);
    object->control=&cx_oom_control;
    cx_initialize_exception(object,cx_class_for(E_OUTOFMEMORY),E_OUTOFMEMORY,NULL);
    object->error.prepare=cx_prepare_oom;
    return TRUE;
}

CxException *cx_recreate_exception(HRESULT hr){
    CxException *object=cx_create_exception(hr);
    CxErrorFields *f=&object->error.fields;
    if(!cx_take_error(f)){RoOriginateError(hr,NULL);cx_take_error(f);}
    else if(f->hr!=hr){
        HRESULT previous=f->hr;
        SetRestrictedErrorInfo(f->details);
        RoTransformError(previous,hr,NULL);
        cx_take_error(f);
    }
    f->hr=hr;
    return object;
}

static void cx_raise(HRESULT hr){
    CxException *object;
    if(hr==E_OUTOFMEMORY){
        InitOnceExecuteOnce(&cx_oom_once,cx_init_oom,NULL,NULL);
        object=&cx_oom_storage.object;
        InterlockedIncrement(&cx_oom_control.strong);
    }else object=cx_recreate_exception(FAILED(hr)?hr:E_INVALIDARG);
    _CxxThrowException(&object,cx_throw_Exception);
}

void WINAPI cx_raise_com(HRESULT hr){cx_raise(hr);}

__attribute__((noreturn)) void WINAPI cx_fail_fast(void){
    _invoke_watson(NULL,NULL,NULL,0,0);
}

HRESULT WINAPI cx_translate_exception(unsigned char translate_alloc){
    int alloc=0;
    CxErrorFields *f=__GetPlatformExceptionInfo(&alloc);
    if(alloc && translate_alloc){RoOriginateError(E_OUTOFMEMORY,NULL);return E_OUTOFMEMORY;}
    if(!f)cx_fail_fast();
    if(f->details)SetRestrictedErrorInfo(f->details);
    return f->hr;
}

void cx_exception_dispose(CxException *object){cx_clear_error(&object->error.fields);}
int cx_exception_hash(CxException *object){return object->error.fields.hr;}

unsigned char cx_exception_equals(CxException *object,IUnknown *other){
    if(!object)cx_raise(E_POINTER);
    if(!other)return 0;
    CxException *identity=NULL;
    if(FAILED(IUnknown_QueryInterface(other,&cx_unknown,(void **)&identity)) || !identity)return 0;
    unsigned char equal=cx_identify(identity) && cx_exception_hash(object)==cx_exception_hash(identity);
    IUnknown_Release((IUnknown *)identity);
    return equal;
}

static HRESULT cx_message(CxException *object,HSTRING *out){
    CxErrorFields *f=&object->error.fields;
    *out=NULL;
    UINT a=SysStringLen(f->description),b=SysStringLen(f->restricted);
    if(!a && !b){
        WCHAR *buffer=NULL;
        DWORD n=FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM|FORMAT_MESSAGE_IGNORE_INSERTS|FORMAT_MESSAGE_ALLOCATE_BUFFER,
                               NULL,(DWORD)f->hr,0,(WCHAR *)&buffer,0,NULL);
        if(!n)return S_OK;
        HRESULT hr=WindowsCreateString(buffer,n,out);LocalFree(buffer);return hr;
    }
    if(!a || !b)return WindowsCreateString(a?f->description:f->restricted,a?a:b,out);
    if((uint64_t)a+b+2>UINT32_MAX)return E_OUTOFMEMORY;
    HSTRING_BUFFER storage;
    WCHAR *chars;
    HRESULT hr=WindowsPreallocateStringBuffer(a+b+2,&chars,&storage);
    if(FAILED(hr))return hr;
    for(UINT i=0;i<a;++i)chars[i]=f->description[i];
    chars[a]='\r';chars[a+1]='\n';
    for(UINT i=0;i<b;++i)chars[a+2+i]=f->restricted[i];
    hr=WindowsPromoteStringBuffer(storage,out);
    if(FAILED(hr))WindowsDeleteStringBuffer(storage);
    return hr;
}

HSTRING cx_exception_message(CxException *self){HSTRING out=NULL;cx_check(cx_message(self,&out));return out;}

/* 所有介面共用完整物件與強引用，次要 vtable 的 MSVC locator 保存子物件偏移。 */
static void *cx_complete(void *view){
    const UINT32 *locator=(*(void ***)view)[-1];
    return (BYTE *)view-locator[1];
}

#include "guest_winrt_ftm.h"

HRESULT WINAPI cx_ex_qi(void *view,REFIID iid,void **out){
    if(!out)return E_POINTER;
    *out=NULL;
    CxException *obj=cx_complete(view);
    unsigned index;
    if(cx_guid_is(iid,&cx_unknown) || cx_guid_is(iid,&cx_inspectable) || cx_guid_is(iid,&cx_agile))index=0;
    else if(cx_guid_is(iid,&cx_printable))index=1;
    else if(cx_guid_is(iid,&cx_equatable))index=2;
    else if(cx_guid_is(iid,&cx_closable))index=3;
    else if(cx_guid_is(iid,&cx_marshal)){
        return winrt_query_ftm((IUnknown *)obj,&obj->marshal,iid,out);
    }else return E_NOINTERFACE;
    *out=obj->views+index;
    InterlockedIncrement(&obj->control->strong);
    return S_OK;
}

ULONG WINAPI cx_ex_addref(void *view){
    CxException *object=cx_complete(view);
    return InterlockedIncrement(&object->control->strong);
}

ULONG WINAPI cx_ex_release(void *view){
    CxException *object=cx_complete(view);
    CxControl *control=object->control;
    ULONG count=InterlockedDecrement(&control->strong);
    if(!count){
        InterlockedExchange(&control->strong,(LONG)0xc0000000U);
        cx_exception_dispose(object);
        if(object->marshal && object->marshal!=(IUnknown *)(uintptr_t)-1)IUnknown_Release(object->marshal);
        cx_control_release_target(control);
        cx_control_release(control);
    }
    return count;
}

HRESULT WINAPI cx_ex_iids(void *view,ULONG *count,GUID **out){
    (void)view;
    if(!count || !out)return E_POINTER;
    *count=0;*out=NULL;return S_OK;
}

HRESULT WINAPI cx_ex_class(void *view,HSTRING *out){
    if(!out)return E_POINTER;
    const CxExceptionClass *kind=cx_identify(cx_complete(view));
    return WindowsCreateString(kind->name,kind->length,out);
}

HRESULT WINAPI cx_ex_trust(void *view,int *level){(void)view;if(!level)return E_POINTER;*level=0;return S_OK;}
HRESULT WINAPI cx_ex_print(void *view,HSTRING *out){return out?cx_message(cx_complete(view),out):E_POINTER;}
HRESULT WINAPI cx_ex_equal(void *view,IUnknown *other,unsigned char *out){
    if(!out)return E_POINTER;
    *out=cx_exception_equals(cx_complete(view),other);return S_OK;
}
HRESULT WINAPI cx_ex_hash(void *view,int *out){if(!out)return E_POINTER;*out=cx_exception_hash(cx_complete(view));return S_OK;}
HRESULT WINAPI cx_ex_close(void *view){cx_exception_dispose(cx_complete(view));return S_OK;}
