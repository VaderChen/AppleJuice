/* C++/CX 客體端共用 Windows 介面。物件、HSTRING、例外記錄與 COM 回呼全在客體位址空間。 */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
/* 部分 MinGW 標頭漏標這三個 Win32 stdcall；其匯入庫與 Windows SDK 都採 WINAPI。 */
#define WindowsPreallocateStringBuffer MingwPreallocateStringBuffer
#define WindowsPromoteStringBuffer MingwPromoteStringBuffer
#define WindowsDeleteStringBuffer MingwDeleteStringBuffer
#include <stddef.h>
#include <windows.h>
#include <objbase.h>
#include <ctxtcall.h>
#include <corecrt_startup.h>
#include <oleauto.h>
#include <roapi.h>
#include <winstring.h>
#include <weakreference.h>
#undef WindowsPreallocateStringBuffer
#undef WindowsPromoteStringBuffer
#undef WindowsDeleteStringBuffer
HRESULT WINAPI WindowsPreallocateStringBuffer(UINT32,WCHAR **,HSTRING_BUFFER *);
HRESULT WINAPI WindowsPromoteStringBuffer(HSTRING_BUFFER,HSTRING *);
HRESULT WINAPI WindowsDeleteStringBuffer(HSTRING_BUFFER);

static const GUID cx_unknown={0,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static const GUID cx_inspectable={0xaf86e2e0,0xb12d,0x4c6a,{0x9c,0x5a,0xd7,0xaa,0x65,0x10,0x1e,0x90}};
static const GUID cx_agile={0x94ea2b94,0xe9cc,0x49e0,{0xc0,0xff,0xee,0x64,0xca,0x8f,0x5b,0x90}};
static const GUID cx_weak={0x37,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static const GUID cx_weak_source={0x38,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static const GUID cx_printable={0xde0cbaeb,0x8065,0x4a45,{0x96,0xb1,0xc9,0xd4,0x43,0xf9,0xba,0xb3}};
static const GUID cx_equatable={0xde0cbaec,0xe077,0x4e92,{0x84,0xbe,0xc6,0xd4,0x8d,0xca,0x30,0x06}};
static const GUID cx_closable={0x30d5a829,0x7fa4,0x4026,{0x83,0xbb,0xd7,0x5b,0xae,0x4e,0xa9,0x9e}};
static const GUID cx_marshal={3,0,0,{0xc0,0,0,0,0,0,0,0x46}};

static int cx_guid_is(REFIID a,REFIID b){
    uint64_t left[2],right[2];
    __builtin_memcpy(left,a,sizeof(left));
    __builtin_memcpy(right,b,sizeof(right));
    return left[0]==right[0] && left[1]==right[1];
}

static __attribute__((noreturn)) void cx_raise(HRESULT hr);

static void cx_check(HRESULT hr){
    if(FAILED(hr))cx_raise(hr);
}

HRESULT WINAPI cx_get_iids(int count,ULONG *written,const GUID *source,GUID **out){
    if(!out || !written)return E_POINTER;
    *out=NULL;
    *written=0;
    if(count<0 || ((unsigned)count && !source) || (size_t)count>SIZE_MAX/sizeof(GUID))return E_INVALIDARG;
    size_t bytes=(size_t)count*sizeof(GUID);
    GUID *copy=CoTaskMemAlloc(bytes);
    if(!copy)return E_OUTOFMEMORY;
    for(int i=0;i<count;++i)copy[i]=source[i];
    *out=copy;
    *written=(ULONG)count;
    return S_OK;
}

typedef struct {
    void **vtable;
    volatile LONG weak,strong;
    IUnknown *target;
    unsigned char combined,aligned,exception;
} CxControl;

static void cx_storage_free(void *object);
static void *cx_storage_try(size_t size,size_t alignment,size_t prefix);
static void cx_control_init(CxControl *control,IUnknown *target,unsigned char combined,
                            unsigned char aligned,unsigned char exception);

static HRESULT WINAPI cx_control_query(CxControl *control,REFIID iid,void **out){
    if(!out)return E_POINTER;
    *out=NULL;
    if(!cx_guid_is(iid,&cx_unknown) && !cx_guid_is(iid,&cx_weak))return E_NOINTERFACE;
    InterlockedIncrement(&control->weak);
    *out=control;
    return S_OK;
}

static ULONG WINAPI cx_control_addref(CxControl *control){return InterlockedIncrement(&control->weak);}

static ULONG WINAPI cx_control_release(CxControl *control){
    ULONG count=InterlockedDecrement(&control->weak);
    if(!count)cx_storage_free(control);
    return count;
}

HRESULT WINAPI cx_control_resolve(CxControl *control,REFIID iid,void **out){
    if(!out)return E_POINTER;
    *out=NULL;
    LONG held=InterlockedCompareExchange(&control->strong,0,0);
    while(held>0){
        LONG previous=InterlockedCompareExchange(&control->strong,held+1,held);
        if(previous==held){
            IUnknown *object=control->target;
            HRESULT hr=IUnknown_QueryInterface(object,iid,out);
            IUnknown_Release(object);
            return hr;
        }
        held=previous;
    }
    return S_OK;
}

static void *cx_control_vtable[]={cx_control_query,cx_control_addref,cx_control_release,cx_control_resolve};

static void cx_control_init(CxControl *control,IUnknown *target,unsigned char combined,
                            unsigned char aligned,unsigned char exception){
    control->vtable=cx_control_vtable;
    control->weak=control->strong=1;
    control->target=target;
    control->combined=combined;
    control->aligned=aligned;
    control->exception=exception;
}

void __thiscall cx_control_construct(CxControl *control,IUnknown *target,unsigned char combined,
                                     unsigned char aligned,unsigned char exception){
    cx_control_init(control,target,combined,aligned,exception);
}

void __thiscall cx_control_release_target(CxControl *control){
    if(!control->combined && control->strong<0){
        void *object=InterlockedExchangePointer((void *volatile *)&control->target,NULL);
        if(object)cx_storage_free(object);
    }
}

IWeakReference *WINAPI cx_get_weak(IUnknown *object){
    if(!object)cx_raise(E_INVALIDARG);
    IWeakReferenceSource *source=NULL;
    cx_check(IUnknown_QueryInterface(object,&cx_weak_source,(void **)&source));
    IWeakReference *weak=NULL;
    HRESULT hr=IWeakReferenceSource_GetWeakReference(source,&weak);
    IWeakReferenceSource_Release(source);
    cx_check(hr);
    return weak;
}

IInspectable *WINAPI cx_resolve_weak(REFIID iid,IWeakReference **weak){
    IInspectable *strong=NULL;
    if(*weak)cx_check(IWeakReference_Resolve(*weak,iid,&strong));
    return strong;
}

#include "guest_vccorlib_heap.inc"
#include "guest_vccorlib_error.inc"
#include "guest_vccorlib_numeric.inc"
#include "guest_vccorlib_type.inc"
#include "guest_vccorlib_object.inc"
#include "guest_vccorlib_projection.inc"
#include "guest_vccorlib_apartment.inc"
#include "guest_vccorlib_factory.inc"
#include "guest_vccorlib_boxing.inc"
#include "guest_vccorlib_module.inc"
#include "guest_vccorlib_event.inc"
