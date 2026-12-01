/* Shell 剪貼簿的 PIDL 由資料提供者定義，所有偏移都相對於同一份 HGLOBAL。 */
#include <shlobj.h>

static const GUID transfer_unknown = {0,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static const GUID transfer_data = {0x10e,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static const GUID transfer_array = {0xb63ea76d,0x1f85,0x456f,{0xa1,0x9c,0x48,0x15,0x9e,0xfa,0x85,0x8b}};
static const GUID transfer_data_handler = {0xb8c0bd9f,0xed24,0x455c,{0x83,0xe6,0xd5,0x39,0x0c,0x4f,0xe8,0xc4}};

static BOOL transfer_equal(const void *a, const void *b, SIZE_T bytes)
{
    const BYTE *left=a, *right=b;
    for (SIZE_T i=0;i<bytes;++i) if (left[i]!=right[i]) return FALSE;
    return TRUE;
}
static void transfer_copy(void *out,const void *source,SIZE_T size)
{
    BYTE *to=out; const BYTE *from=source;
    for (SIZE_T i=0;i<size;++i) to[i]=from[i];
}
static CLIPFORMAT transfer_id_format(void) { return (CLIPFORMAT)RegisterClipboardFormatW(L"Shell IDList Array"); }

static PCUIDLIST_RELATIVE transfer_pidl(const BYTE *base,SIZE_T size,SIZE_T header,UINT offset)
{
    if (offset<header || offset>size) return NULL;
    for (SIZE_T at=offset;size-at>=sizeof(USHORT);) {
        UINT cb=base[at] | ((UINT)base[at+1]<<8);
        if (!cb) return (PCUIDLIST_RELATIVE)(base+offset);
        if (cb<sizeof(USHORT) || cb>size-at) break;
        at+=cb;
    }
    return NULL;
}

static HRESULT transfer_make_array(PIDLIST_ABSOLUTE *ids,UINT count,HRESULT status,IShellItemArray **out)
{
    if (SUCCEEDED(status)) status=SHCreateShellItemArrayFromIDLists(count,(PCIDLIST_ABSOLUTE_ARRAY)ids,out);
    for (UINT i=0;i<count;++i) ILFree(ids[i]);
    CoTaskMemFree(ids);
    return status;
}
static HRESULT transfer_cida_array(HGLOBAL handle,IShellItemArray **out)
{
    SIZE_T size=GlobalSize(handle);
    if (size<2*sizeof(UINT)) return DV_E_FORMATETC;
    const CIDA *data=GlobalLock(handle);
    if (!data) return DV_E_STGMEDIUM;
    HRESULT status=DV_E_FORMATETC;
    UINT total=data->cidl, count=0;
    PIDLIST_ABSOLUTE *ids=NULL;
    SIZE_T allocation;
    if (total && total<=size/sizeof(UINT)-2 && !__builtin_mul_overflow((SIZE_T)total,sizeof(*ids),&allocation)) {
        SIZE_T header=((SIZE_T)total+2)*sizeof(UINT);
        const BYTE *base=(const BYTE*)data;
        PCIDLIST_ABSOLUTE parent=transfer_pidl(base,size,header,data->aoffset[0]);
        if (parent) {
            ids=CoTaskMemAlloc(allocation);
            status=ids?S_OK:E_OUTOFMEMORY;
            while (SUCCEEDED(status) && count<total) {
                PCUIDLIST_RELATIVE child=transfer_pidl(base,size,header,data->aoffset[count+1]);
                if (!child) status=DV_E_FORMATETC;
                else if (!(ids[count]=ILCombine(parent,child))) status=E_OUTOFMEMORY;
                else ++count;
            }
        }
    }
    GlobalUnlock(handle);
    return transfer_make_array(ids,count,status,out);
}
static HRESULT transfer_drop_array(HDROP drop,IShellItemArray **out)
{
    UINT total=DragQueryFileW(drop,0xffffffffu,NULL,0), count=0;
    SIZE_T allocation;
    if (!total || __builtin_mul_overflow((SIZE_T)total,sizeof(PIDLIST_ABSOLUTE),&allocation)) return DV_E_FORMATETC;
    PIDLIST_ABSOLUTE *ids=CoTaskMemAlloc(allocation);
    if (!ids) return E_OUTOFMEMORY;
    HRESULT status=S_OK;
    while (count<total) {
        UINT length=DragQueryFileW(drop,count,NULL,0);
        if (!length || length>=32768) { status=DV_E_FORMATETC; break; }
        WCHAR *path=CoTaskMemAlloc(((SIZE_T)length+1)*sizeof(*path));
        if (!path) { status=E_OUTOFMEMORY; break; }
        if (DragQueryFileW(drop,count,path,length+1)!=length) status=DV_E_FORMATETC;
        else if (!(ids[count]=ILCreateFromPathW(path))) status=HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
        CoTaskMemFree(path);
        if (FAILED(status)) break;
        ++count;
    }
    return transfer_make_array(ids,count,status,out);
}

/* 底層陣列處理項目及屬性；此包裝在整個陣列生命期持有來源 IDataObject。 */
typedef struct {
    IShellItemArray iface;
    LONG refs;
    IShellItemArray *items;
    IDataObject *source;
} TransferArray;
static HRESULT WINAPI transfer_array_query(IShellItemArray *self,REFIID iid,void **out)
{
    if (!out) return E_POINTER;
    *out=NULL;
    if (!iid || (!transfer_equal(iid,&transfer_array,sizeof(GUID)) &&
                 !transfer_equal(iid,&transfer_unknown,sizeof(GUID)))) return E_NOINTERFACE;
    IShellItemArray_AddRef(self); *out=self;
    return S_OK;
}
static ULONG WINAPI transfer_array_add(IShellItemArray *self)
{
    return InterlockedIncrement(&((TransferArray*)self)->refs);
}
static ULONG WINAPI transfer_array_release(IShellItemArray *self)
{
    TransferArray *array=(TransferArray*)self;
    ULONG refs=InterlockedDecrement(&array->refs);
    if (!refs) {
        IShellItemArray_Release(array->items);
        IDataObject_Release(array->source);
        CoTaskMemFree(array);
    }
    return refs;
}
static HRESULT WINAPI transfer_array_bind(IShellItemArray *self,IBindCtx *ctx,REFGUID handler,REFIID iid,void **out)
{
    TransferArray *array=(TransferArray*)self;
    if (handler && transfer_equal(handler,&transfer_data_handler,sizeof(GUID)))
        return IDataObject_QueryInterface(array->source,iid,out);
    return IShellItemArray_BindToHandler(array->items,ctx,handler,iid,out);
}
static HRESULT WINAPI transfer_array_store(IShellItemArray *self,GETPROPERTYSTOREFLAGS flags,REFIID iid,void **out)
{ return IShellItemArray_GetPropertyStore(((TransferArray*)self)->items,flags,iid,out); }
static HRESULT WINAPI transfer_array_description(IShellItemArray *self,REFPROPERTYKEY key,REFIID iid,void **out)
{ return IShellItemArray_GetPropertyDescriptionList(((TransferArray*)self)->items,key,iid,out); }
static HRESULT WINAPI transfer_array_attrs(IShellItemArray *self,SIATTRIBFLAGS flags,SFGAOF mask,SFGAOF *attrs)
{ return IShellItemArray_GetAttributes(((TransferArray*)self)->items,flags,mask,attrs); }
static HRESULT WINAPI transfer_array_count(IShellItemArray *self,DWORD *count)
{ return IShellItemArray_GetCount(((TransferArray*)self)->items,count); }
static HRESULT WINAPI transfer_array_item(IShellItemArray *self,DWORD index,IShellItem **item)
{ return IShellItemArray_GetItemAt(((TransferArray*)self)->items,index,item); }
static HRESULT WINAPI transfer_array_enum(IShellItemArray *self,IEnumShellItems **items)
{ return IShellItemArray_EnumItems(((TransferArray*)self)->items,items); }
static IShellItemArrayVtbl transfer_array_table = {
    transfer_array_query,transfer_array_add,transfer_array_release,transfer_array_bind,transfer_array_store,
    transfer_array_description,transfer_array_attrs,transfer_array_count,transfer_array_item,transfer_array_enum
};
__declspec(dllexport) __typeof__(SHCreateShellItemArrayFromDataObject) GuestSHCreateShellItemArrayFromDataObject;
__declspec(dllexport) HRESULT WINAPI GuestSHCreateShellItemArrayFromDataObject(IDataObject *source,REFIID iid,void **out)
{
    if (!out) return E_POINTER;
    *out=NULL;
    if (!source || !iid) return E_INVALIDARG;
    if (!transfer_equal(iid,&transfer_array,sizeof(GUID)) && !transfer_equal(iid,&transfer_unknown,sizeof(GUID)))
        return E_NOINTERFACE;
    FORMATETC format={transfer_id_format(),NULL,DVASPECT_CONTENT,-1,TYMED_HGLOBAL};
    STGMEDIUM medium={0};
    HRESULT status=IDataObject_GetData(source,&format,&medium);
    if (status==DV_E_FORMATETC || status==DV_E_TYMED || status==E_NOTIMPL) {
        format.cfFormat=CF_HDROP;
        status=IDataObject_GetData(source,&format,&medium);
    }
    if (FAILED(status)) return status;
    IShellItemArray *items=NULL;
    if (medium.tymed!=TYMED_HGLOBAL || !medium.hGlobal) status=DV_E_STGMEDIUM;
    else if (format.cfFormat==CF_HDROP) status=transfer_drop_array((HDROP)medium.hGlobal,&items);
    else status=transfer_cida_array(medium.hGlobal,&items);
    ReleaseStgMedium(&medium);
    if (FAILED(status)) return status;
    TransferArray *array=CoTaskMemAlloc(sizeof(*array));
    if (!array) { IShellItemArray_Release(items); return E_OUTOFMEMORY; }
    *array=(TransferArray){{&transfer_array_table},1,items,source};
    IDataObject_AddRef(source);
    *out=&array->iface;
    return S_OK;
}
