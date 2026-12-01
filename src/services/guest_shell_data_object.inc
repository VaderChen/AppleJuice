#include <urlmon.h>
#include <stddef.h>

typedef struct TransferFormat {
    struct TransferFormat *next;
    LONG refs;
    FORMATETC format;
    STGMEDIUM medium;
} TransferFormat;
typedef struct {
    IDataObject iface;
    LONG refs;
    SRWLOCK lock;
    TransferFormat *formats;
    IDataObject *inner;
    IDataAdviseHolder *advise;
} TransferObject;

static BOOL transfer_device_equal(const DVTARGETDEVICE *a,const DVTARGETDEVICE *b)
{
    return a==b || (a && b && a->tdSize==b->tdSize && transfer_equal(a,b,a->tdSize));
}
static HRESULT transfer_format_copy(FORMATETC *out,const FORMATETC *input)
{
    *out=*input;
    if (!input->ptd) return S_OK;
    if (input->ptd->tdSize<offsetof(DVTARGETDEVICE,tdData)) return DV_E_DVTARGETDEVICE;
    out->ptd=CoTaskMemAlloc(input->ptd->tdSize);
    if (!out->ptd) return E_OUTOFMEMORY;
    transfer_copy(out->ptd,input->ptd,input->ptd->tdSize);
    return S_OK;
}
static HRESULT transfer_compare_format(const FORMATETC *have,const FORMATETC *want)
{
    if (have->cfFormat!=want->cfFormat) return DV_E_FORMATETC;
    if (have->dwAspect!=want->dwAspect) return DV_E_DVASPECT;
    if (have->lindex!=want->lindex) return DV_E_LINDEX;
    if (!transfer_device_equal(have->ptd,want->ptd)) return DV_E_DVTARGETDEVICE;
    return (have->tymed & want->tymed)?S_OK:DV_E_TYMED;
}
static HRESULT transfer_medium_copy(const STGMEDIUM *source,STGMEDIUM *out)
{
    if (!source->pUnkForRelease || source->tymed==TYMED_FILE ||
        source->tymed==TYMED_ISTREAM || source->tymed==TYMED_ISTORAGE)
        return CopyStgMedium(source,out);
    IUnknown_AddRef(source->pUnkForRelease);
    *out=*source;
    return S_OK;
}
static void transfer_format_drop(TransferFormat *slot)
{
    if (slot && !InterlockedDecrement(&slot->refs)) {
        ReleaseStgMedium(&slot->medium);
        CoTaskMemFree(slot->format.ptd);
        CoTaskMemFree(slot);
    }
}
static HRESULT transfer_find(TransferObject *object,const FORMATETC *format,TransferFormat **found)
{
    HRESULT status=DV_E_FORMATETC;
    *found=NULL;
    AcquireSRWLockExclusive(&object->lock);
    for (TransferFormat *slot=object->formats;slot;slot=slot->next) {
        HRESULT hr=transfer_compare_format(&slot->format,format);
        if (hr==S_OK) { InterlockedIncrement(&slot->refs); *found=slot; status=hr; break; }
        if (hr!=DV_E_FORMATETC) status=hr;
    }
    ReleaseSRWLockExclusive(&object->lock);
    return status;
}
static HRESULT WINAPI transfer_object_query(IDataObject *self,REFIID iid,void **out)
{
    if (!out) return E_POINTER;
    *out=NULL;
    if (!iid || (!transfer_equal(iid,&transfer_data,sizeof(GUID)) &&
                 !transfer_equal(iid,&transfer_unknown,sizeof(GUID)))) return E_NOINTERFACE;
    IDataObject_AddRef(self); *out=self;
    return S_OK;
}
static ULONG WINAPI transfer_object_add(IDataObject *self)
{ return InterlockedIncrement(&((TransferObject*)self)->refs); }
static ULONG WINAPI transfer_object_drop(IDataObject *self)
{
    TransferObject *object=(TransferObject*)self;
    ULONG refs=InterlockedDecrement(&object->refs);
    if (!refs) {
        TransferFormat *slot=object->formats;
        while (slot) { TransferFormat *next=slot->next; transfer_format_drop(slot); slot=next; }
        if (object->advise) IDataAdviseHolder_Release(object->advise);
        if (object->inner) IDataObject_Release(object->inner);
        CoTaskMemFree(object);
    }
    return refs;
}
static HRESULT WINAPI transfer_object_get(IDataObject *self,FORMATETC *format,STGMEDIUM *out)
{
    if (!format || !out) return E_POINTER;
    *out=(STGMEDIUM){0};
    TransferObject *object=(TransferObject*)self;
    TransferFormat *slot;
    HRESULT status=transfer_find(object,format,&slot);
    if (!slot) return object->inner?IDataObject_GetData(object->inner,format,out):status;
    status=transfer_medium_copy(&slot->medium,out);
    transfer_format_drop(slot);
    return status;
}
static HRESULT WINAPI transfer_object_can_get(IDataObject *self,FORMATETC *format)
{
    if (!format) return E_POINTER;
    TransferObject *object=(TransferObject*)self;
    TransferFormat *slot;
    HRESULT status=transfer_find(object,format,&slot);
    if (slot) transfer_format_drop(slot);
    else if (object->inner) status=IDataObject_QueryGetData(object->inner,format);
    return status;
}
static HRESULT transfer_medium_here(const STGMEDIUM *from,STGMEDIUM *to)
{
    if (to->tymed!=from->tymed || !to->hGlobal) return DV_E_TYMED;
    if (to->tymed==TYMED_HGLOBAL) {
        SIZE_T size=GlobalSize(from->hGlobal);
        if (GlobalSize(to->hGlobal)<size) return STG_E_MEDIUMFULL;
        if (from->hGlobal==to->hGlobal) return S_OK;
        const BYTE *a=GlobalLock(from->hGlobal);
        BYTE *b=GlobalLock(to->hGlobal);
        if (a && b) transfer_copy(b,a,size);
        if (b) GlobalUnlock(to->hGlobal);
        if (a) GlobalUnlock(from->hGlobal);
        return a && b?S_OK:DV_E_STGMEDIUM;
    }
    if (to->tymed==TYMED_ISTORAGE) return IStorage_CopyTo(from->pstg,0,NULL,NULL,to->pstg);
    if (to->tymed==TYMED_ISTREAM) {
        LARGE_INTEGER zero={0},back;
        ULARGE_INTEGER mark,all; all.QuadPart=~(ULONGLONG)0;
        HRESULT hr=IStream_Seek(from->pstm,zero,STREAM_SEEK_CUR,&mark);
        if (FAILED(hr)) return hr;
        hr=IStream_Seek(from->pstm,zero,STREAM_SEEK_SET,NULL);
        if (SUCCEEDED(hr)) hr=IStream_CopyTo(from->pstm,to->pstm,all,NULL,NULL);
        back.QuadPart=(LONGLONG)mark.QuadPart;
        HRESULT restore=IStream_Seek(from->pstm,back,STREAM_SEEK_SET,NULL);
        return FAILED(hr)?hr:restore;
    }
    if (to->tymed==TYMED_FILE) return CopyFileW(from->lpszFileName,to->lpszFileName,FALSE)?S_OK:HRESULT_FROM_WIN32(GetLastError());
    return DV_E_TYMED;
}
static HRESULT WINAPI transfer_object_here(IDataObject *self,FORMATETC *format,STGMEDIUM *medium)
{
    if (!format || !medium) return E_POINTER;
    if (!(format->tymed & medium->tymed)) return DV_E_TYMED;
    TransferObject *object=(TransferObject*)self;
    FORMATETC wanted=*format; wanted.tymed=medium->tymed;
    TransferFormat *slot;
    HRESULT hr=transfer_find(object,&wanted,&slot);
    if (!slot) return object->inner?IDataObject_GetDataHere(object->inner,format,medium):hr;
    hr=transfer_medium_here(&slot->medium,medium);
    transfer_format_drop(slot);
    return hr;
}
static HRESULT WINAPI transfer_object_canonical(IDataObject *self,FORMATETC *in,FORMATETC *out)
{
    if (!in || !out) return E_POINTER;
    TransferObject *object=(TransferObject*)self;
    TransferFormat *slot;
    HRESULT hr=transfer_find(object,in,&slot);
    if (!slot && object->inner) return IDataObject_GetCanonicalFormatEtc(object->inner,in,out);
    *out=*in; out->ptd=NULL;
    transfer_format_drop(slot);
    return SUCCEEDED(hr)?DATA_S_SAMEFORMATETC:hr;
}
static HRESULT WINAPI transfer_object_set(IDataObject *self,FORMATETC *format,STGMEDIUM *medium,BOOL take)
{
    if (!format || !medium) return E_POINTER;
    if (!format->cfFormat) return DV_E_FORMATETC;
    if (!medium->tymed || (medium->tymed & (medium->tymed-1)) || !(format->tymed & medium->tymed)) return DV_E_TYMED;
    TransferFormat *slot=CoTaskMemAlloc(sizeof(*slot));
    if (!slot) return E_OUTOFMEMORY;
    HRESULT hr=transfer_format_copy(&slot->format,format);
    if (FAILED(hr)) { CoTaskMemFree(slot); return hr; }
    if (take) slot->medium=*medium;
    else if (FAILED(hr=transfer_medium_copy(medium,&slot->medium))) {
        CoTaskMemFree(slot->format.ptd); CoTaskMemFree(slot); return hr;
    }
    slot->refs=1; slot->format.tymed=medium->tymed;
    TransferObject *object=(TransferObject*)self;
    AcquireSRWLockExclusive(&object->lock);
    TransferFormat **at=&object->formats;
    while (*at && FAILED(transfer_compare_format(&(*at)->format,&slot->format))) at=&(*at)->next;
    TransferFormat *old=*at; slot->next=old?old->next:NULL; *at=slot;
    IDataAdviseHolder *advise=object->advise;
    ReleaseSRWLockExclusive(&object->lock);
    transfer_format_drop(old);
    if (advise) IDataAdviseHolder_SendOnDataChange(advise,self,0,0);
    return S_OK;
}

typedef struct { FORMATETC *entries; UINT count,capacity; } TransferFormats;
static HRESULT transfer_list_add(TransferFormats *list,const FORMATETC *format)
{
    for (UINT i=0;i<list->count;++i) {
        HRESULT match=transfer_compare_format(&list->entries[i],format);
        if (SUCCEEDED(match) || match==DV_E_TYMED) { list->entries[i].tymed|=format->tymed; return S_OK; }
    }
    if (list->count==list->capacity) {
        UINT next=list->capacity?list->capacity*2:8;
        SIZE_T allocation;
        if (next<=list->capacity || __builtin_mul_overflow((SIZE_T)next,sizeof(*list->entries),&allocation)) return E_OUTOFMEMORY;
        FORMATETC *more=CoTaskMemRealloc(list->entries,allocation);
        if (!more) return E_OUTOFMEMORY;
        list->entries=more; list->capacity=next;
    }
    HRESULT status=transfer_format_copy(&list->entries[list->count],format);
    if (SUCCEEDED(status)) ++list->count;
    return status;
}
static HRESULT WINAPI transfer_object_enum(IDataObject *self,DWORD direction,IEnumFORMATETC **out)
{
    if (!out) return E_POINTER;
    *out=NULL;
    if (direction!=DATADIR_GET && direction!=DATADIR_SET) return E_INVALIDARG;
    TransferObject *object=(TransferObject*)self;
    TransferFormats list={0};
    HRESULT status=S_OK;
    AcquireSRWLockExclusive(&object->lock);
    for (TransferFormat *slot=object->formats;slot && SUCCEEDED(status);slot=slot->next)
        status=transfer_list_add(&list,&slot->format);
    ReleaseSRWLockExclusive(&object->lock);
    if (SUCCEEDED(status) && object->inner) {
        IEnumFORMATETC *items=NULL;
        status=IDataObject_EnumFormatEtc(object->inner,direction,&items);
        if (status==E_NOTIMPL || status==OLE_S_USEREG) status=S_OK;
        if (SUCCEEDED(status) && items) {
            for (;;) {
                FORMATETC format={0}; ULONG fetched=0;
                status=IEnumFORMATETC_Next(items,1,&format,&fetched);
                if (status!=S_OK || !fetched) { if (SUCCEEDED(status)) status=S_OK; break; }
                status=transfer_list_add(&list,&format);
                CoTaskMemFree(format.ptd);
                if (FAILED(status)) break;
            }
            IEnumFORMATETC_Release(items);
        }
    }
    if (SUCCEEDED(status)) status=SHCreateStdEnumFmtEtc(list.count,list.entries,out);
    for (UINT i=0;i<list.count;++i) CoTaskMemFree(list.entries[i].ptd);
    CoTaskMemFree(list.entries);
    return status;
}
static HRESULT transfer_holder(TransferObject *object,IDataAdviseHolder **out)
{
    AcquireSRWLockExclusive(&object->lock);
    HRESULT hr=S_OK;
    if (!object->advise) hr=CreateDataAdviseHolder(&object->advise);
    *out=object->advise;
    ReleaseSRWLockExclusive(&object->lock);
    return hr;
}
static HRESULT WINAPI transfer_object_advise(IDataObject *self,FORMATETC *format,DWORD flags,IAdviseSink *sink,DWORD *cookie)
{
    IDataAdviseHolder *holder;
    HRESULT hr=transfer_holder((TransferObject*)self,&holder);
    return FAILED(hr)?hr:IDataAdviseHolder_Advise(holder,self,format,flags,sink,cookie);
}
static HRESULT WINAPI transfer_object_unadvise(IDataObject *self,DWORD cookie)
{
    IDataAdviseHolder *holder;
    HRESULT hr=transfer_holder((TransferObject*)self,&holder);
    return FAILED(hr)?hr:IDataAdviseHolder_Unadvise(holder,cookie);
}
static HRESULT WINAPI transfer_object_connections(IDataObject *self,IEnumSTATDATA **out)
{
    IDataAdviseHolder *holder;
    HRESULT hr=transfer_holder((TransferObject*)self,&holder);
    return FAILED(hr)?hr:IDataAdviseHolder_EnumAdvise(holder,out);
}
static IDataObjectVtbl transfer_object_table = {
    transfer_object_query,transfer_object_add,transfer_object_drop,transfer_object_get,transfer_object_here,
    transfer_object_can_get,transfer_object_canonical,transfer_object_set,transfer_object_enum,
    transfer_object_advise,transfer_object_unadvise,transfer_object_connections
};
static HRESULT transfer_set_ids(IDataObject *object,PCIDLIST_ABSOLUTE parent,UINT count,
                                PCUIDLIST_RELATIVE_ARRAY children,BOOL single)
{
    if (!children || count>0xffffffffu/sizeof(UINT)-2) return E_INVALIDARG;
    UINT folder_bytes=parent?ILGetSize(parent):sizeof(USHORT);
    SIZE_T header=((SIZE_T)count+2)*sizeof(UINT);
    if (!folder_bytes || folder_bytes>0xffffffffu-header) return E_INVALIDARG;
    SIZE_T total=header+folder_bytes;
    for (UINT i=0;i<count;++i) {
        UINT size=ILGetSize(children[i]);
        if (size<=sizeof(USHORT) || size>0xffffffffu-total ||
            (single && size!=(UINT)children[i]->mkid.cb+sizeof(USHORT))) return E_INVALIDARG;
        total+=size;
    }
    HGLOBAL handle=GlobalAlloc(GMEM_MOVEABLE,total);
    if (!handle) return E_OUTOFMEMORY;
    CIDA *data=GlobalLock(handle);
    if (!data) { GlobalFree(handle); return E_OUTOFMEMORY; }
    data->cidl=count; data->aoffset[0]=(UINT)header;
    BYTE *base=(BYTE*)data;
    if (parent) transfer_copy(base+header,parent,folder_bytes);
    else base[header]=base[header+1]=0;
    SIZE_T at=header+folder_bytes;
    for (UINT i=0;i<count;++i) {
        UINT size=ILGetSize(children[i]);
        if (size<=sizeof(USHORT) || size>total-at) { GlobalUnlock(handle); GlobalFree(handle); return E_INVALIDARG; }
        data->aoffset[i+1]=(UINT)at; transfer_copy(base+at,children[i],size); at+=size;
    }
    GlobalUnlock(handle);
    FORMATETC format={transfer_id_format(),NULL,DVASPECT_CONTENT,-1,TYMED_HGLOBAL};
    STGMEDIUM medium={.tymed=TYMED_HGLOBAL,.hGlobal=handle};
    HRESULT hr=IDataObject_SetData(object,&format,&medium,TRUE);
    if (FAILED(hr)) GlobalFree(handle);
    return hr;
}
static HRESULT transfer_create(PCIDLIST_ABSOLUTE parent,UINT count,PCUIDLIST_RELATIVE_ARRAY ids,
                               IDataObject *inner,REFIID iid,void **out,BOOL single)
{
    if (!out) return E_POINTER;
    *out=NULL;
    if (!iid || (count && !ids)) return E_INVALIDARG;
    if (!transfer_equal(iid,&transfer_data,sizeof(GUID)) && !transfer_equal(iid,&transfer_unknown,sizeof(GUID)))
        return E_NOINTERFACE;
    TransferObject *object=CoTaskMemAlloc(sizeof(*object));
    if (!object) return E_OUTOFMEMORY;
    *object=(TransferObject){.iface={&transfer_object_table},.refs=1,.inner=inner};
    if (inner) IDataObject_AddRef(inner);
    HRESULT hr=count?transfer_set_ids(&object->iface,parent,count,ids,single):S_OK;
    if (FAILED(hr)) IDataObject_Release(&object->iface);
    else *out=&object->iface;
    return hr;
}
__declspec(dllexport) __typeof__(SHCreateDataObject) GuestSHCreateDataObject;
__declspec(dllexport) HRESULT WINAPI GuestSHCreateDataObject(PCIDLIST_ABSOLUTE parent,UINT count,
    PCUITEMID_CHILD_ARRAY ids,IDataObject *inner,REFIID iid,void **out)
{
    return transfer_create(parent,count,(PCUIDLIST_RELATIVE_ARRAY)ids,inner,iid,out,TRUE);
}
__declspec(dllexport) __typeof__(CIDLData_CreateFromIDArray) GuestCIDLData_CreateFromIDArray;
__declspec(dllexport) HRESULT WINAPI GuestCIDLData_CreateFromIDArray(PCIDLIST_ABSOLUTE parent,UINT count,
    PCUIDLIST_RELATIVE_ARRAY ids,IDataObject **out)
{
    return transfer_create(parent,count,ids,NULL,&transfer_data,(void**)out,FALSE);
}
